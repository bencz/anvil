/* Facts that MachineIR printers use for instruction selection: which GPR
 * vregs hold a known constant (their only definition is a MOV of an
 * immediate, so every use sees that value) or a known symbol address (a
 * SYMBOL_ADDR not through the GOT), how often each vreg is used, and which
 * of them still need their definition because some use cannot encode the
 * value in place.  The target decides what it can encode. */
#ifndef ANVIL_BACKEND_MIR_ISEL_H
#define ANVIL_BACKEND_MIR_ISEL_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct anvil_strbuf;

/* A stack argument's byte `imm` (an INCOMING_STACK_ARG's or a
 * CALL_STACK_ARG's) at `base` bytes into the frame the printer addresses:
 * false unless imm and base are not negative and base + imm fits an int,
 * which goes to *offset. */
static inline bool anvil_mir_isel_stack_offset(int64_t imm, int base, int *offset)
{
    if (imm < 0 || base < 0 || imm > INT32_MAX || !anvil_mir_isel_fits_int32(imm + base))
        return false;
    *offset = base + (int)imm;
    return true;
}

/* Whether operand `use` of instruction `index` will be encoded as the
 * immediate `value` by the target's printer. */
typedef bool (*anvil_mir_isel_takes_imm_fn)(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value);
/* The same for an address: `symbol` + `offset`, or (symbol NULL) the frame
 * slot's address + `offset`, which the printer spells in the instruction
 * (as a memory operand's displacement and base).  For a load's or store's
 * base, `address_align` is what the address it reads (with the
 * instruction's displacement) is known to be a multiple of: a power of two,
 * 1 when nothing is known. */
typedef bool (*anvil_mir_isel_takes_symbol_fn)(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol,
                                               int64_t offset, uint32_t address_align);

/* Whether the LOAD or SPILL_LOAD `info`, of the general register value
 * `def`, leaves the register zero above the value's width as the target
 * prints that form (a zero-extending load, or one into a cleared register);
 * the facts' known-zero widths (anvil_mir_isel_zero_extended) read it.  The
 * facts' readers (low_bits) are known when it is asked. */
typedef bool (*anvil_mir_isel_load_zero_extends_fn)(void *ctx, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def);

typedef struct {
    const anvil_mir_func_t *mir;
    size_t num_vregs;
    uint8_t *def_count;  /* saturating; UINT8_MAX also marks non-MOV definitions */
    uint8_t *use_count;  /* saturating */
    int64_t *constant;   /* the immediate, or the offset from `symbol` */
    const char **symbol; /* a known symbol address, else NULL */
    uint32_t *symbol_align; /* what that symbol's address is a multiple of (0: unknown) */
    int32_t *frame_slot; /* a known frame slot's address: the slot + 1, else 0 */
    bool *materialize;   /* false: no use needs the register */
    anvil_mir_opcode_t *def_op;  /* of the only definition (INVALID: several) */
    uint8_t *width;      /* low bits that can be nonzero in the register (0: unknown) */
    bool *low_bits;      /* every reader needs only the value's own bits */
    bool *zero_tested;   /* every reader tells only whether it is zero */
    /* The value whose ABI extension (anvil_mir_set_vreg_extended) the
     * register still holds: itself or what a copy copied; NO_VREG: none. */
    anvil_mir_vreg_t *extended_as;
    /* anvil_mir_isel_low_parts_build: the register holds only the high
     * part of symbol + low_offset. */
    bool *low_part;
    int64_t *low_offset;
} anvil_mir_isel_facts_t;

/* A takes-symbol hook for printers whose plain (not indexed) loads and
 * stores take a frame slot's address as their base and displacement, and
 * that keep every symbol's address (or its high part,
 * anvil_mir_isel_low_parts_build) in a register. */
bool anvil_mir_isel_takes_frame_base(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                                     uint32_t address_align);

/* The rule of a target whose unsigned loads zero-extend into the whole
 * register and whose reloads are the unsigned load of the slot's size,
 * whatever the value's sign: a reload from a slot no wider than the value. */
bool anvil_mir_isel_unsigned_loads_zero_extend(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def);

/* Any hook may be NULL: nothing is encoded in place then, and no load is
 * known to zero-extend. */
bool anvil_mir_isel_facts_build(anvil_mir_isel_facts_t *facts, const anvil_mir_func_t *mir, anvil_mir_isel_takes_imm_fn takes_imm,
                                anvil_mir_isel_takes_symbol_fn takes_symbol, anvil_mir_isel_load_zero_extends_fn zero_extends, void *ctx);
void anvil_mir_isel_facts_destroy(anvil_mir_isel_facts_t *facts);

/* The constant a GPR vreg holds. */
bool anvil_mir_isel_constant(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, int64_t *out);
/* The bits of the floating-point constant an FPR vreg holds (its one
 * definition a MOV of them, or a copy of a value that holds them). */
bool anvil_mir_isel_fp_constant(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, uint64_t *bits);
/* Whether FPR `vreg` holds a constant, and (`zero`) whether it is +0.0 or
 * -0.0. */
bool anvil_mir_isel_fp_known(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, bool *zero);
/* The constant a GPR vreg holds in no register (anvil_mir_isel_in_place):
 * each reader prints it as an immediate. */
bool anvil_mir_isel_unheld_constant(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, int64_t *out);
/* The symbol address (plus offset) a GPR vreg holds. */
bool anvil_mir_isel_symbol(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, const char **symbol, int64_t *offset);
/* The frame slot whose address (plus offset) a GPR vreg holds. */
bool anvil_mir_isel_frame_address(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, int *slot, int64_t *offset);

/* The value a load defines or a store writes when use `use` of the access
 * at `index` is its base address (anvil_mir_op_address_operand), else
 * ANVIL_MIR_NO_VREG. */
anvil_mir_vreg_t anvil_mir_isel_accessed_value(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, size_t use);
/* Targets that build a symbol's address in two parts (a high part in a
 * register, a low part added to it) can spell the low part as the
 * displacement of the accesses based on it.  After the facts: a vreg holds only the high part of symbol + offset
 * + d when its definitions are all SYMBOL_ADDR (not through the GOT) and
 * every reader is a load or store based on it with no index and the same
 * displacement d, which `takes_low_part` accepts (it gets symbol, offset +
 * d and the alignment of that address).  Its definition then prints the
 * high part alone and every access the low part, with no displacement of
 * its own.  A copy, a spill or any other reader keeps the whole address. */
bool anvil_mir_isel_low_parts_build(anvil_mir_isel_facts_t *facts, anvil_mir_isel_takes_symbol_fn takes_low_part, void *ctx);
/* Whether `vreg` holds only the high part of `symbol` + `offset` (the
 * address every access based on it reads). */
bool anvil_mir_isel_low_part(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, const char **symbol, int64_t *offset);
/* What `symbol` + `offset` is a multiple of, the symbol's address being one
 * of `symbol_align` (0: unknown): a power of two, 1 when nothing is known. */
uint32_t anvil_mir_isel_address_align(uint32_t symbol_align, int64_t offset);
/* The bits of a floating constant of `size_bits` held in a MOV's immediate:
 * the low 32 for a single, all 64 for a double.  Zero is +0.0. */
uint64_t anvil_mir_isel_fp_bits(uint16_t size_bits, int64_t value);

/* The opcode of `vreg`'s definitions, when they all share it
 * (ANVIL_MIR_OP_INVALID when they differ or there is none): a printer that knows what its form of that instruction
 * leaves in the upper bits (a narrow load extending, a narrow operation
 * zeroing) can skip an extension. */
anvil_mir_opcode_t anvil_mir_isel_def_op(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg);

/* Whether the register holding `vreg` is zero above the value's own width:
 * its only definition is a non-negative constant, an AND with one, a ZEXT,
 * a load or reload the printer's anvil_mir_isel_load_zero_extends_fn says
 * it prints zero-extending, a logical right shift by a constant (below a
 * word, of an operand zero above its own width), a compare, a shift left,
 * add, or or xor at least a word wide of such operands whose result fits
 * the register, a truncation of a value bounded within the narrower width,
 * a bit count of an operand bounded within the count's width, or a copy of
 * such a value.  It holds for a printer whose forms of those operations
 * and copies write the whole register or leave its upper bits zero; a
 * narrower form keeping the register's upper bits is covered where the
 * rule asks its operand bounded (the shift right), and a printer whose
 * 32-bit forms keep a 64-bit register's upper half reads the facts within
 * the low word only.  There a ZEXT of the value is a copy. */
bool anvil_mir_isel_zero_extended(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg);
/* Whether `op`'s 32-bit form leaves the upper half of a 64-bit register
 * zero on a target whose 32-bit register writes clear it (its 32-bit
 * integer operations, loads and moves, and its scalar forms: bit counts,
 * byte swaps and byte-reversed loads, rotates, high multiplies, each ending
 * in a 32-bit register write): a 32-to-64-bit zero extension in the same
 * register is then nothing. */
bool anvil_mir_isel_writes_zero_extended(anvil_mir_opcode_t op);
/* Whether extending `src` (`src_bytes` wide, `src_info` its vreg) to
 * `dst_bytes` by `sign_extend` needs only a copy: a narrow load of the same
 * signedness already extended it (a printer's loads extend narrow integers
 * by their signedness to `load_bytes`, and zero-extended ones to the whole
 * register), the ABI handed it over so extended (an argument or a call's
 * result, anvil_mir_set_vreg_extended, and copies of them), or the value is
 * zero above its width (anvil_mir_isel_zero_extended), for a sign extension
 * a width below the source's (its sign bit clear). */
bool anvil_mir_isel_already_extended(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *src_info, int src_bytes,
                                     int dst_bytes, bool sign_extend, int load_bytes);

/* Whether every reader of `vreg` needs only the bits of its own width: a
 * store of it, a truncation, an == / != compare with zero, or an extension
 * read only by such compares.  A printer
 * may then leave any definition of it (a narrow load) unextended: the
 * register's upper bits are read by nothing. */
bool anvil_mir_isel_low_bits_only(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg);

/* Whether `vreg` has a definition and every reader of it only compares it
 * with zero for == or !=, or extends it for readers that only do so (what
 * the low-bits fact counts as a zero test; a value nothing reads is so).
 * A printer that left a narrow load unextended may then leave such an
 * extension of it a copy, its tests reading the load's own bits. */
bool anvil_mir_isel_zero_tested_only(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg);

/* Whether the MOV or SYMBOL_ADDR defining `vreg` must still be emitted. */
bool anvil_mir_isel_materialize(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg);
/* Whether the register of `vreg`, an access's base, holds its whole address:
 * materialized, and not only a symbol's high part whose low part the access
 * adds (anvil_mir_isel_low_part).  Only such a base may be paired with
 * another access or written back (pre- and post-indexed, update forms). */
bool anvil_mir_isel_whole_address(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg);

/* Whether the compare at `index` is consumed only by the BR_COND right after
 * it, so the printer can branch on the condition flags instead. */
bool anvil_mir_isel_feeds_next_branch(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info);
/* The same for the condition of the SELECT right after it (a conditional
 * move on the flags). */
bool anvil_mir_isel_feeds_next_select(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info);

/* For a target whose instructions set the condition flags only in their
 * explicit forms (compares, tests, flag-setting variants of arithmetic):
 * whether `info` prints in a form that leaves them.  Moves, constants,
 * loads, stores (not memory updates), addresses, integer arithmetic,
 * logic, shifts and extensions do; floating-point division and absolute
 * value too.  A target narrows it in its anvil_mir_keeps_flags_fn. */
bool anvil_mir_isel_leaves_explicit_flags(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info);

/* Whether every instruction strictly between `from` and `to` (one block)
 * leaves the condition flags: it prints nothing (a constant never
 * materialized), reads `skip`'s value as a BR_COND's or SELECT's
 * condition (the readers of the flags being kept; ANVIL_MIR_NO_VREG:
 * none), or the target's `keeps` says so (for a ZEXT reader too). */
bool anvil_mir_isel_flags_kept(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t from, size_t to, anvil_mir_vreg_t skip,
                               anvil_mir_keeps_flags_fn keeps, void *ctx);

/* The readers of the flags of the compare (integer or FP) at `index`: its
 * result, defined there alone, is read only as the condition of BR_COND
 * and SELECT instructions later in its block, at least one, or with
 * several readers also by ZEXT instructions before the last
 * (anvil_mir_flag_readers_last), and the flags survive from the compare to
 * the last of them (anvil_mir_isel_flags_kept).  The last reader's index;
 * SIZE_MAX when that is not so.  A printer then sets the flags once, every
 * select and branch reads them, and the result needs its register only for
 * the ZEXT readers (anvil_mir_isel_flag_extensions): the printer
 * materializes it there from the flags, keeping them. */
size_t anvil_mir_isel_flag_readers(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_keeps_flags_fn keeps,
                                   void *ctx);

/* The ZEXT readers of the compare at `index` before its last flag reader
 * `last` (anvil_mir_isel_flag_readers): how many (*extension: the first). */
size_t anvil_mir_isel_flag_extensions(const anvil_mir_func_t *mir, size_t index, size_t last, size_t *extension);

/* x + (a cmp b) among flag readers: of the flag readers of the compare at
 * `index` up to `last`, one ZEXT (*extension) whose result only an ADD
 * before `last` reads (*add, its other operand *other; general
 * registers).  A target that adds a condition to a register prints the ADD
 * so on the kept flags and nothing for the extension. */
bool anvil_mir_isel_flag_reader_add(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t last, size_t *extension,
                                    size_t *add, anvil_mir_vreg_t *other);

/* x & c tested against zero: the AND at `index` of a general register
 * with a constant (*mask) whose only reader shortly after
 * (anvil_mir_isel_fold_reader) is its == 0 or != 0 compare with flag
 * readers (anvil_mir_isel_flag_readers), the flags surviving from the AND
 * to that compare.  The AND then prints as a test of its operand under the
 * mask that writes no allocated register, the compare as nothing.  The
 * compare's index; SIZE_MAX when there is none.  The target checks that
 * its test encodes the mask. */
size_t anvil_mir_isel_and_test(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_keeps_flags_fn keeps,
                               void *ctx, int64_t *mask);

/* The instruction defining `vreg` nearest before `index` in its block, at
 * most `window` back; SIZE_MAX when there is none. */
size_t anvil_mir_isel_definition_before(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t vreg, size_t window);

/* Folding an instruction into its reader (a load as a memory operand, a
 * shift as a shifted operand): the instruction reading `index`'s result,
 * its only reader, at most `window` instructions on in the same block,
 * provided nothing between writes a register `index` reads, clobbers its
 * registers' class or calls (`memory`: or writes memory).  SIZE_MAX when
 * there is none.  Needs the register assignment. */
size_t anvil_mir_isel_fold_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t window, bool memory);

/* Whether the printer prints the ZEXT or SEXT (`op`) of `src` at
 * instruction `index` as a copy of it (nothing when both share a
 * register), by the same rule its extension emitter follows. */
typedef bool (*anvil_mir_isel_extension_copy_fn)(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                                 const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info);

/* Whether the ZEXT or SEXT at `index` adds bits no reader observes: its
 * only reader shifts it left by a constant at least that many bits (and
 * less than its width), so a copy of its source would do. */
bool anvil_mir_isel_extension_unobserved(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index);

/* Before allocation: sinks compares to their branches
 * (anvil_mir_sink_compares), then, with facts built in `facts` by the
 * printer's own rules (as anvil_mir_isel_facts_build: the rules may read
 * the constants already known there) and destroyed before returning, marks
 * registerless (anvil_mir_set_registerless) the constants no printed
 * instruction materializes and the integer compares whose only reader is
 * the branch right after (the printer branches on the flags).  The printer
 * must then never need their registers.  The extensions `extension_copy`
 * prints as copies are marked so (anvil_mir_set_instr_prints_copy), for the
 * allocator's copy hints. */
bool anvil_mir_isel_mark_registerless(anvil_mir_func_t *mir, anvil_mir_isel_facts_t *facts, anvil_mir_isel_takes_imm_fn takes_imm,
                                      anvil_mir_isel_takes_symbol_fn takes_symbol, anvil_mir_isel_load_zero_extends_fn zero_extends,
                                      anvil_mir_isel_extension_copy_fn extension_copy, void *ctx);
/* Whether instruction `index` respects its registerless result (prints it
 * as nothing, or as flags for the next branch): printers fail otherwise
 * rather than write a register that holds something else. */
bool anvil_mir_isel_registerless_ok(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info);
/* Whether no register holds `vreg`, so each reader prints its constant in
 * place: marked registerless, or a definition the printer skips because
 * every reader takes it in place (anvil_mir_isel_materialize).  A value made
 * after the registerless marking (a constant rematerialized for a spill) can
 * be the second without the first. */
bool anvil_mir_isel_in_place(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg);

/* Whether an instruction the printers print writes physical register
 * `phys` of `reg_class`: as its result or its printer scratch (constants
 * never materialized write nothing).  A callee-saved register needs saving
 * exactly then. */
bool anvil_mir_isel_writes(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_reg_class_t reg_class, int phys);

/* The registers of an allocation pool (`count` of them) that a call
 * preserves (not in `call_clobbers`) and printed code writes, in the pool's
 * order: those a prologue saves.  Fills `saved` (room for `count`) and
 * returns how many. */
size_t anvil_mir_isel_saved_registers(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_reg_class_t reg_class, const int *pool,
                                      size_t count, uint64_t call_clobbers, int *saved);

/* An allocation pool's `count` registers less those set in `excluded` (a
 * register numbered below 0 or from 64 is kept), in order: fills `kept`
 * (room for `count`) and returns how many.  A frame's base register leaves the pool
 * this way, and anvil_mir_isel_save_frame_base saves it. */
size_t anvil_mir_isel_pool_without(const int *pool, size_t count, uint64_t excluded, int *kept);

/* A frame base `reg` of `reg_class` kept out of the allocation's pool
 * (anvil_mir_isel_pool_without) for the prologue to set: false when the
 * printed code writes it (MachineIR allocated with another pool) or the
 * `capacity` entries of `saved` are full, else appended to the `*count`
 * saved registers unless listed. */
bool anvil_mir_isel_save_frame_base(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_reg_class_t reg_class, int reg, int *saved,
                                    size_t *count, size_t capacity);

/* The only reader of `index`'s result, at most `window` instructions on
 * in the same block with no call between; SIZE_MAX when there is none. */
size_t anvil_mir_isel_only_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t window);

/* The instructions apart a fold may still join, after a load (or an
 * incoming stack argument) too: the printers' folds,
 * anvil_mir_isel_load_operand, anvil_mir_isel_storage_compare_reader, the
 * printers' compares of a value in memory and anvil_mir_isel_schedule_glue. */
enum { ANVIL_MIR_ISEL_FOLD_WINDOW = 8 };

/* The two-address operation that may read the load (or the incoming stack
 * argument) at `index` from memory (an RX-style operand): its only reader
 * shortly after with no memory or address register written between
 * (anvil_mir_isel_fold_reader), an ADD,
 * SUB, AND, OR, XOR or MUL (FP: ADD, SUB, MUL, DIV) of the load's class
 * and width with the load on the right (either side when it commutes),
 * the other operand in a register (`other`), and a result register that
 * is the other operand's or no address register (it receives the other
 * operand before the memory is read) nor, for a commutative operation, the
 * load's (no copy is needed then without the fold); not an instruction
 * anvil_mir_isel_reads_carry names, which targets print from the flags,
 * reading their operands' registers.  SIZE_MAX when there is none. */
size_t anvil_mir_isel_load_operand(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_vreg_t *other);

/* Whether the operation at `index` may read one of its operands from
 * memory by anvil_mir_isel_load_operand: the operand's load or incoming
 * stack argument, within the fold's window before it, names it as the
 * operation it may fold into (a printer can still decline).  A printer then
 * cannot count on the operation's register form, nor on what that form
 * leaves unchanged (the flags). */
bool anvil_mir_isel_reads_folded_load(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index);

/* Whether instruction `reader` compares the general-register value `load`
 * of `bits` bits with another value (not itself): `load`'s side in
 * *load_is_lhs, the other operand in *other.  A memory operand may then
 * stand for a loaded `load` (anvil_mir_isel_fold_reader). */
bool anvil_mir_isel_compare_reads(const anvil_mir_func_t *mir, size_t reader, anvil_mir_vreg_t load, unsigned bits, bool *load_is_lhs,
                                  anvil_mir_vreg_t *other);

/* The compare that may read the general-register load (or incoming stack
 * argument) at `index`, no volatile or byte-reversed access, from memory: its only reader shortly
 * after (anvil_mir_isel_fold_reader: nothing between writes memory or the
 * address's registers), or, when that reader is an extension (SEXT, ZEXT)
 * into a wider register, the extension's only reader shortly after with
 * nothing between writing memory or the address's registers either; a
 * compare reading the value on the left (anvil_mir_isel_compare_reads).
 * *extension: the extension's index (SIZE_MAX: none); *other: the
 * compare's right operand.  SIZE_MAX when there is none.  Needs the
 * register assignment. */
size_t anvil_mir_isel_storage_compare_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index,
                                             size_t *extension, anvil_mir_vreg_t *other);

/* The integer compare that holds with its operands swapped (a < b as
 * b > a). */
anvil_mir_opcode_t anvil_mir_isel_swapped_compare(anvil_mir_opcode_t op);

/* Ordering compare `op` (strict or not, less or greater) in the unsigned or
 * signed order; any other opcode as it is. */
anvil_mir_opcode_t anvil_mir_isel_compare_in_order(anvil_mir_opcode_t op, bool is_unsigned);

/* A compare under `op`, at `compare_bits`, of a value read from `bits`-wide
 * storage through `extension` (ANVIL_MIR_OP_SEXT or ANVIL_MIR_OP_ZEXT, which
 * widens it, or ANVIL_MIR_OP_INVALID: read as it is) with the constant
 * `value`: whether the compare *storage_op of the storage itself with
 * *storage has the same outcome, by the rule the IR's narrowing uses
 * (anvil_narrow_compare_constant; *storage_op: `op` in the storage's
 * order). */
bool anvil_mir_isel_storage_compare(unsigned bits, anvil_mir_opcode_t extension, anvil_mir_opcode_t op, unsigned compare_bits, int64_t value,
                                    int64_t *storage, anvil_mir_opcode_t *storage_op);

/* The ADD or SUB that may compute the product at `index` in one
 * multiply-add: the integer MUL of two values printed in their registers
 * (not anvil_mir_isel_in_place: no immediate or shift form) whose
 * only reader shortly after, with neither factor's register written between
 * (anvil_mir_isel_fold_reader), adds it to another value of its width
 * printed in its register (either side) or subtracts it from one
 * (*subtract); that value in *addend.  SIZE_MAX when there is none. */
size_t anvil_mir_isel_multiply_add(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, bool *subtract,
                                   anvil_mir_vreg_t *addend);

/* An AND, OR or XOR of two values in registers with a complement (NOT, or
 * XOR with all ones of the width) folded in, one instruction at `at`:
 * operands[0] logic ~operands[1] (`result` false), or ~(operands[0] logic
 * operands[1]) (`result` true). */
typedef struct {
    size_t at;
    anvil_mir_opcode_t logic;
    bool result;
    anvil_mir_vreg_t operands[2];
} anvil_mir_isel_complement_t;

/* The complement fold starting at `index`, which prints nothing: a
 * complement whose only reader shortly after (anvil_mir_isel_fold_reader)
 * is an AND, OR or XOR of its width with another value in a register, or
 * else a logic operation whose only reader shortly after is its
 * complement, neither operand's register written between.  False when
 * there is none. */
bool anvil_mir_isel_complement(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_isel_complement_t *found);

/* Operands of a 64-bit multiply that extend 32-bit values (lhs, rhs). */
typedef struct {
    size_t extension[2];       /* the SEXT or ZEXT defining it; SIZE_MAX: not taken */
    anvil_mir_vreg_t source[2];
    bool is_signed[2];
} anvil_mir_widening_t;
/* The bit selecting use `use` (0: lhs, 1: rhs) of a widening multiply, and
 * both of them. */
#define ANVIL_MIR_WIDENING_OPERAND(use) (1u << (use))
#define ANVIL_MIR_WIDENING_BOTH (ANVIL_MIR_WIDENING_OPERAND(0) | ANVIL_MIR_WIDENING_OPERAND(1))
/* Whether the general-register MUL at `index`, 64 bits wide, has each
 * operand selected by `operands` (ANVIL_MIR_WIDENING_OPERAND; distinct values)
 * defined shortly before in its block by a SEXT or ZEXT from 32 bits read
 * only by it, the source in a register nothing writes before the MUL with
 * those extensions left unprinted: a widening multiply of the sources
 * computes the product. */
bool anvil_mir_isel_widening_multiply(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, unsigned operands,
                                      anvil_mir_widening_t *out);
/* The MUL the 32-to-64-bit extension at `index` feeds as above, its only
 * reader shortly after (SIZE_MAX: none). */
size_t anvil_mir_isel_widening_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index);
/* The MUL of a product of two extended words (both operands, as above)
 * whose earlier extension is `index`, *found its operands and *later the
 * other extension; SIZE_MAX when `index` starts none (*later unwritten).  A printer folding
 * both extensions into the product starts there. */
size_t anvil_mir_isel_widening_start(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_widening_t *found,
                                     size_t *later);

/* Whether a later instruction of `index`'s block reads `vreg` before any
 * redefines it, so the result at `index` never shares its register (false
 * says nothing of a value live out of the block). */
bool anvil_mir_isel_read_later(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t vreg);

/* The first instruction after `index` in its block that prints anything
 * (constants never materialized print nothing); SIZE_MAX when there is
 * none. */
size_t anvil_mir_isel_next_printed(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index);

/* The register allocation gave `vreg` (-1: none, spilled, or no vreg). */
int anvil_mir_isel_register(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg);
/* Whether `reg` is one of the `count` registers of `regs` (NULL: none). */
bool anvil_mir_isel_register_listed(const int *regs, size_t count, int reg);

/* Whether `op` only moves data (a register copy, a spill store or reload).
 * Such a move leaves the condition flags unless the printer's code for it
 * writes them, which the target's anvil_mir_keeps_flags_fn tells (a reload
 * that extends a narrow value, or reaches its slot through an address
 * computed first, may write them). */
bool anvil_mir_isel_moves_data(anvil_mir_opcode_t op);

/* After allocation: whether `vreg` occupies general register `phys` or
 * storage it shares (a registerless value holds none, whatever the
 * allocator named). */
bool anvil_mir_isel_holds_gpr(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg, int phys);

/* After allocation: the first instruction after `index` in its block that
 * reads or writes general register `phys` (a registerless value holds
 * none), *writes telling whether it defines it; SIZE_MAX when the block
 * ends, or a call, a general-register clobber or printer scratch comes,
 * first.  Writeback addressing (an add of a constant to a base register
 * folded into the next access through it, or an access folded into the
 * next add to its base) starts from it. */
size_t anvil_mir_isel_next_gpr_access(const anvil_mir_func_t *mir, size_t index, int phys, bool *writes);

/* The extension (SEXT or ZEXT into a wider general register) right after
 * `index` that is the only reader of its general-register result, in
 * *extension; SIZE_MAX when there is none.  A load followed by it is one
 * extending load into the extension's register. */
size_t anvil_mir_isel_extending_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_instr_info_t *extension);

/* Whether nothing strictly between instructions `from` and `to` writes the
 * register holding `vreg` (or clobbers it, or calls); constants never
 * materialized write nothing. */
bool anvil_mir_isel_keeps(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t from, size_t to, anvil_mir_vreg_t vreg);
/* The same, with the `count` instructions of `unprinted` writing nothing
 * (a printer prints them as part of another; a call is still a call). */
bool anvil_mir_isel_keeps_past(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t from, size_t to, anvil_mir_vreg_t vreg,
                               const size_t *unprinted, size_t count);

/* How a multiply by the constant `value` (`width` bits) runs without a
 * multiplier: by 2^shift, a shift; by 2^shift + 1 (shift >= 1), x + (x <<
 * shift), which a target with a shifted operand or a scaled address takes
 * in one instruction. */
typedef enum { ANVIL_MIR_MUL_MULTIPLY, ANVIL_MIR_MUL_SHIFT, ANVIL_MIR_MUL_SHIFT_ADD } anvil_mir_mul_form_t;
anvil_mir_mul_form_t anvil_mir_isel_mul_form(int64_t value, unsigned width, unsigned *shift);

/* Whether an instruction may call: a call, or one that declares clobbers
 * (its printed form calls a helper or, as an atomic sequence, writes
 * registers a call would). */
bool anvil_mir_isel_calls(const anvil_mir_instr_info_t *info);
/* Whether the RET at `index` ends a sibling call (anvil_mir_set_instr_tail):
 * the call's jump left the function already, the RET prints nothing. */
bool anvil_mir_isel_sibling_return(const anvil_mir_func_t *mir, size_t index);
struct anvil_strbuf;
/* A call's instruction, printed into `text`, goes where it runs: a sibling
 * call's (`tail`) after the epilogue, as the exit `epilogue` prints once it
 * has restored the frame, any other call's appended to `code`.  `text` is
 * destroyed; false when it failed or holds nothing. */
bool anvil_mir_isel_place_call(struct anvil_strbuf *code, struct anvil_strbuf *text, bool tail, void (*epilogue)(void *printer, const char *exit),
                               void *printer);

/* Counter loops: a natural loop holding no other loop, not headed by the
 * entry, whose counter j counts by one to zero: one definition outside the
 * loop, whose block every entry into the loop passes (from the function's
 * entry and from the loop's exits), and in the loop only an in-place step
 * (STEP: j = j + 1, the count_to_zero shape, or j = j - 1) and its test
 * with zero consumed by the branch after it (TEST, then BRANCH: on j != 0
 * or j == 0, back to the header, out of the loop or within it), wherever
 * else the loop exits (counted loops with breaks, rotated or not).  On a
 * target with a counter register of its own, `counter_bits` wide (not
 * `counts_in_place`), a j narrower than the register has its branch leave
 * the loop on one side: the register wraps apart from such a j once both
 * pass zero (to all ones, j to 2^bits - 1), and the loop then never
 * reaches j's next zero.  A target with a decrement-and-branch counter
 * counts j in it, the step its only change: after the definition (INIT for
 * -j, INIT_DOWN for j itself) it sets its counter, prints nothing for TEST
 * and branches on the counter (BRANCH taken toward the block of a nonzero
 * count, a jump to the other after it unless it comes next, where the
 * target branches only on a nonzero count).  STEP prints nothing: the
 * loop is counted only where the counter's register holds what j's
 * readers need, j read nowhere else in the loop and outside it only
 * between INIT and the loop (after INIT in its block, or in a block
 * reached from it that reaches the loop without passing either), or, on a
 * target counting in j's own register (`counts_in_place`), j counting
 * down, the register then j itself (one counting up holds -j, read
 * outside only by == / != tests with zero, which the negation keeps).  A
 * counter beside a j keeping its own step would pay its setup on every
 * entry for at most the test it saves per iteration, which needs trip
 * counts MachineIR does not have.  With `calls_clobber_counter` (a
 * special register) the stretch between INIT and the loop neither calls
 * nor holds another loop (which could set the register again), and the
 * loop, wherever its blocks are laid out, calls (anvil_mir_isel_calls)
 * only from cold blocks: such an instruction takes SAVE, the target
 * keeping the counter across it.  A counter narrower than
 * `narrowest_counter` bits, which the target cannot count modulo its
 * width, stays as it is.  `roles` has one entry per instruction. */
enum {
    ANVIL_MIR_COUNTER_NONE,
    ANVIL_MIR_COUNTER_INIT,
    ANVIL_MIR_COUNTER_INIT_DOWN,
    ANVIL_MIR_COUNTER_STEP,
    ANVIL_MIR_COUNTER_TEST,
    ANVIL_MIR_COUNTER_BRANCH,
    ANVIL_MIR_COUNTER_SAVE
};
/* The block a counter loop's BRANCH (`branch`, after a TEST of opcode
 * `test`) goes to while the counter, stepped, is not zero, and the one it
 * goes to at zero. */
anvil_mir_block_t anvil_mir_counter_targets(anvil_mir_opcode_t test, const anvil_mir_instr_info_t *branch, anvil_mir_block_t *at_zero);
bool anvil_mir_counter_loops(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, bool calls_clobber_counter, bool counts_in_place,
                             unsigned counter_bits, unsigned narrowest_counter, uint8_t *roles);

/* Lane widenings whose lanes need no order: `order_free` (one entry per
 * instruction) is true for a WIDEN_LOW or WIDEN_HIGH of an integer
 * extension whose result may be held with its lanes permuted in whole units
 * of `unit_bits`, the same permutation for every such widening.  That holds
 * when the vectors those results reach (through copies, integer lane-wise
 * operations and dot products, whose lane groups fit a unit) come from such
 * widenings or are uniform (splats), and are read in the end only by
 * integer reductions of every lane: a reduction sums (ands, ors, ...) the
 * same lanes in any order, and both operands of every operation are
 * permuted alike, so each lane meets its own partners.  A vector read or
 * made any other way (a load, a store, an extract, an FP operation, a
 * call's result, a parameter or any other vector with no definition in the
 * function) keeps every widening it meets in order.  False only on
 * allocation failure. */
bool anvil_mir_lane_order_free(const anvil_mir_func_t *mir, unsigned unit_bits, bool *order_free);
/* What a counter loop's INIT `info` (instruction `index`) negates: x of
 * j = -x at j's width, whose count -j is x itself; NO_VREG otherwise. */
anvil_mir_vreg_t anvil_mir_counter_negated(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);

/* Block layout after allocation.  A block (not the entry or the frame
 * block) that prints
 * nothing but its final unconditional jump (copies within one register:
 * PHI moves the allocator made free) is not printed (`skip`); a branch to
 * it goes where it leads (`forward`, through chains), and the block a
 * printer falls into after block b is `next[b]` (num_blocks: none).  The
 * headers of hot loops (anvil_mir_loop_header_blocks) are `aligned` when
 * the function aligns loops (anvil_mir_func_set_loop_alignment). */
typedef struct {
    anvil_mir_block_t *forward;
    anvil_mir_block_t *next;
    bool *skip;
    bool *aligned;
    size_t num_blocks;
} anvil_mir_layout_t;

bool anvil_mir_layout_build(anvil_mir_layout_t *layout, const anvil_mir_func_t *mir);
/* Appends to `code` the GNU assembler directive aligning block `block`
 * (`.p2align` with its padding limit), when it is aligned: a hot loop's
 * first printed block (anvil_mir_loop_header_blocks).  The padding runs
 * only when the block before falls into it. */
void anvil_mir_layout_print_alignment(struct anvil_strbuf *code, const anvil_mir_layout_t *layout, const anvil_mir_func_t *mir, anvil_mir_block_t block);
void anvil_mir_layout_destroy(anvil_mir_layout_t *layout);
/* Where a branch to `block` lands (the block itself without a layout). */
anvil_mir_block_t anvil_mir_layout_target(const anvil_mir_layout_t *layout, anvil_mir_block_t block);
/* Whether a branch from `from` to `target` falls through. */
bool anvil_mir_layout_falls_into(const anvil_mir_layout_t *layout, anvil_mir_block_t from, anvil_mir_block_t target);

/* Whether the blocks before `frame_block` (anvil_mir_frame_block) can run
 * without the frame: compares only the next branch reads (registerless),
 * branches, returns of nothing and constants never materialized, reading no
 * spilled value.  A printer then places its prologue at frame_block and
 * returns from those blocks without an epilogue. */
bool anvil_mir_isel_frameless_prefix(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_block_t frame_block);

/* x + (a cmp b): an integer compare at `index` (not feeding a branch or
 * select) read only by a zero extension right after it, read only by an
 * add right after that.  Fills the two indexes and the add's other
 * operand: a printer adds the condition itself (a conditional increment,
 * or an add of the carry) and prints nothing for the extension. */
bool anvil_mir_isel_condition_add(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t *extension, size_t *add,
                                  anvil_mir_vreg_t *other);

/* A carry chain, as the word pairs of a 64-bit add or subtract on a 32-bit
 * target compute it (anvil_wide_add_sub): an unsigned compare at `compare` read as
 * x + (a u< b) or x - (a u< b) (`step`, the shape of
 * anvil_mir_isel_condition_add, `incoming` being x); `chained`, when the
 * step's only reader, the printed instruction after it, adds y to its
 * result or subtracts y from it (`addend`), else SIZE_MAX: x + y + carry,
 * x - y - borrow, one add or subtract with carry where the target has it.
 * `constant`, when the compare's operand is a constant moved into a register
 * for it alone (a compare that takes no such immediate), is that move, else
 * SIZE_MAX: the chain does without the compare, so the move prints nothing. */
typedef struct {
    size_t compare, extension, step, chained, constant;
    anvil_mir_vreg_t incoming, addend;
    bool subtract;
} anvil_mir_isel_carry_t;

/* The chain of the ADD or SUB at `index` (s = a + b, s = a - b), its
 * members consecutive in printed instructions (anvil_mir_isel_next_printed;
 * operands match as one vreg or one constant): the compare its carry
 * answers follows the add (s u< b or s u< a), then its extension and the
 * step; the one of its borrow (a u< b or b u> a) is right before the
 * subtract, the extension and the step after it, or before the extension,
 * the step right after the subtract.  The step is the same operation.  A
 * move of the compare's constant operand read by the compare alone may sit
 * right before the compare (between an add and its compare).  A printer
 * whose add or subtract leaves the carry (borrow) prints nothing for the
 * compare, that move and the extension. */
bool anvil_mir_isel_carry_chain(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_isel_carry_t *out);
/* The step at the compare `compare` (x + (a u< b), with `subtract`
 * x - (a u< b), the extension and the step the printed instructions after
 * the compare) and what is chained to it, the compare's own flags being
 * the carry (borrow). */
bool anvil_mir_isel_carry_step(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t compare, bool subtract, anvil_mir_isel_carry_t *out);
/* Whether instruction `index` is the step of a carry chain or step, or
 * its chained instruction: a printer may print it from the flags, reading
 * its other operands from their registers, so no fold may take them. */
bool anvil_mir_isel_reads_carry(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index);

/* The carry chains and steps of a function as a printer meets them, in
 * printing order.  anvil_mir_isel_carry_next tells what to print at each
 * instruction; the printer's `accept` decides whether it prints a chain
 * found at its add, at the compare before its subtract
 * (ANVIL_MIR_CARRY_CHAIN, anvil_mir_isel_carry_chain: the add or subtract
 * leaves the carry or borrow) or a step found at its compare
 * (ANVIL_MIR_CARRY_COMPARE, anvil_mir_isel_carry_step: the compare's own
 * flags are the carry or borrow); `source` is that add, subtract or
 * compare. */
typedef enum { ANVIL_MIR_CARRY_CHAIN, ANVIL_MIR_CARRY_COMPARE } anvil_mir_isel_carry_kind_t;
typedef bool (*anvil_mir_isel_carry_accept_fn)(void *printer, anvil_mir_isel_carry_kind_t kind, size_t source, const anvil_mir_isel_carry_t *carry);
typedef enum {
    ANVIL_MIR_CARRY_PRINT,   /* no part of a chain: print it as usual */
    ANVIL_MIR_CARRY_NOTHING, /* a compare, its constant's move or an extension the carry stands for, or the chained instruction the step computed */
    ANVIL_MIR_CARRY_SOURCE,  /* the chain's add or subtract: print it leaving the carry (borrow) */
    ANVIL_MIR_CARRY_FLAGS,   /* a step's compare: print it leaving the carry (borrow) */
    ANVIL_MIR_CARRY_STEP,    /* the step, from state.carry */
} anvil_mir_isel_carry_action_t;
typedef struct {
    anvil_mir_isel_carry_t carry; /* the chain or step being printed */
    size_t source;                /* its add or subtract; SIZE_MAX for a step */
    size_t chained;               /* the chained instruction the step computed; SIZE_MAX: none */
    bool active;                  /* carry's instructions up to the step are still to print */
} anvil_mir_isel_carry_state_t;

void anvil_mir_isel_carry_state_init(anvil_mir_isel_carry_state_t *state);
anvil_mir_isel_carry_action_t anvil_mir_isel_carry_next(anvil_mir_isel_carry_state_t *state, const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts,
                                                        size_t index, anvil_mir_isel_carry_accept_fn accept, void *printer);
/* The add (ANVIL_MIR_CARRY_SOURCE) or compare (ANVIL_MIR_CARRY_FLAGS) just
 * printed left no carry: the rest of its chain prints as usual.  Not for a
 * subtract, whose compare printed nothing. */
void anvil_mir_isel_carry_drop(anvil_mir_isel_carry_state_t *state);
/* The step computed the chained instruction too: it prints nothing. */
void anvil_mir_isel_carry_took_chained(anvil_mir_isel_carry_state_t *state);
/* Whether instruction `index` prints as part of the chain being printed
 * (another fold must not take it). */
bool anvil_mir_isel_carry_claims(const anvil_mir_isel_carry_state_t *state, size_t index);

/* -(a cmp b): the integer compare at `index`, of general registers, read
 * only by the ZEXT right after it, read only by the NEG after that
 * (*extension, *negate).  A target whose instruction writes all ones where
 * a condition holds prints it at the NEG on the compare's flags, the
 * extension as nothing. */
bool anvil_mir_isel_condition_mask(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t *extension, size_t *negate);

/* The instruction at `index` computes one arm of the SELECT that alone
 * reads it, within `window` instructions, its operands' registers kept
 * until then (anvil_mir_isel_fold_reader): the SELECT's index and *arm,
 * 1 (then) or 2 (else); SIZE_MAX otherwise.  A target whose conditional
 * select applies the operation to one arm prints it there, the instruction
 * as nothing. */
size_t anvil_mir_isel_select_arm(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t window, unsigned *arm);

/* The folds a target's printer makes beyond those every printer shares,
 * as scheduling must keep them (anvil_mir_isel_schedule_glue). */
enum {
    ANVIL_MIR_GLUE_LOAD_OPERAND = 1u << 0,     /* a load into its only reader (a memory operand) */
    ANVIL_MIR_GLUE_EXTENDING_LOAD = 1u << 1,   /* a load into the extension reading it alone */
    ANVIL_MIR_GLUE_SHIFTED_OPERAND = 1u << 2,  /* a shift or extension into the add, subtract or logic operation reading it */
    ANVIL_MIR_GLUE_MULTIPLY_ADD = 1u << 3,     /* a product into the add or subtract reading it */
    ANVIL_MIR_GLUE_ROTATE_MASK = 1u << 4,      /* shifts, masks and extensions into each other (anvil_mir_rotate_mask_pair) */
    ANVIL_MIR_GLUE_SELECT_ARM = 1u << 5,       /* an operation into the select reading it as an arm */
    ANVIL_MIR_GLUE_PAIRS = 1u << 6,            /* neighbouring accesses of one kind through one base */
    ANVIL_MIR_GLUE_WRITEBACK = 1u << 7,        /* an access and the add of its base next to it, either way */
};

/* What scheduling (anvil_mir_schedule) keeps together, `glued[i]` telling
 * that instruction i stays right before i + 1: the folds every printer
 * shares (carry chains and steps, conditions added or masked, a compare
 * and its single reader, a value and a compare reading it after nothing
 * but copies and constants, a value and the copy that is its only reader,
 * a mask tested against zero) and the `folds` (ANVIL_MIR_GLUE_*) of the
 * target, a value with its reader within ANVIL_MIR_ISEL_FOLD_WINDOW and
 * what lies between.  Judged before allocation, so wider than the
 * printers' own rules.  False without memory. */
bool anvil_mir_isel_schedule_glue(const anvil_mir_func_t *mir, unsigned folds, bool *glued);

#endif
