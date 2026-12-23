/* Rotate-and-mask: a value rotated left within a register and ANDed with a
 * constant mask, the operation of the rotate-and-mask instructions some
 * targets have (one instruction for a shift by a constant, an AND with a
 * contiguous mask, or one of each).  A printer describes an instruction as
 * one (anvil_rotate_mask_of), composes it with the instruction reading its
 * result when that is the only reader shortly after
 * (anvil_mir_rotate_mask_pair), and spells the composition when its mask is
 * one run of ones that its instructions take. */
#ifndef ANVIL_ROTATE_MASK_H
#define ANVIL_ROTATE_MASK_H

#include "mir_isel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    unsigned width;   /* the register bits rotated: 32 or 64 */
    unsigned rotate;  /* left, below width */
    uint64_t mask;    /* within width */
} anvil_rotate_mask_t;

/* `op` (SHL or SHR by `imm`, AND with `imm`, MUL by a power of two `imm`,
 * ZEXT whose source's bits are the mask `imm`) on `bits`-bit operands as a rotate-and-mask of a
 * `width`-bit register (bits <= width; the result's bits above `bits` are
 * zero). */
bool anvil_rotate_mask_of(anvil_mir_opcode_t op, int64_t imm, unsigned bits, unsigned width, anvil_rotate_mask_t *out);

/* `first`, then `second` on its result. */
anvil_rotate_mask_t anvil_rotate_mask_then(const anvil_rotate_mask_t *first, const anvil_rotate_mask_t *second);

/* Whether `mask` (its low `width` bits, 2 to 64) is one run of ones,
 * possibly wrapping around from the most significant bit to the least:
 * from bit `begin` to bit `end`, numbered from the most significant (bit 0)
 * as the rotate-and-mask instructions number them; begin > end when it
 * wraps (bits begin..width-1 and 0..end).  All ones is the run 0..width-1;
 * zero is none. */
bool anvil_rotate_mask_bit_range(uint64_t mask, unsigned width, unsigned *begin, unsigned *end);

/* Whether the mask is one run of ones, without wrapping (begin <= end). */
bool anvil_rotate_mask_run(const anvil_rotate_mask_t *rm, unsigned *begin, unsigned *end);
/* Whether it is one run, wrapping or not (anvil_rotate_mask_bit_range). */
bool anvil_rotate_mask_range(const anvil_rotate_mask_t *rm, unsigned *begin, unsigned *end);

/* The instruction at `index` (an operation anvil_rotate_mask_of takes, its
 * second operand a constant, or a zero extension from 8, 16 or 32 bits:
 * an AND of its operand's register) read only by another such shortly after with
 * nothing writing its first operand's register between (see
 * anvil_mir_isel_fold_reader), the reader taking the result as its first
 * operand (either, for an AND): their composition, the reader and the
 * first operand.  Both on operands of one width, or the first on 32 bits
 * and the reader on 64 reading its zero extension (`between`, otherwise
 * SIZE_MAX: the composition makes it unneeded).  The composition rotates
 * at least `min_width` bits (the operands' width when wider). */
bool anvil_mir_rotate_mask_pair(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, unsigned min_width,
                                anvil_rotate_mask_t *out, size_t *reader, size_t *between, anvil_mir_vreg_t *source);

/* A bit-field insert: base with the bits of rm.mask replaced by those of
 * field rotated left by rm.rotate, OR(AND(base, ~mask), F) where F is
 * field's rotate-and-mask (one instruction, or a pair as
 * anvil_mir_rotate_mask_pair composes it) with that mask, each value read
 * once.  The members print nothing; the OR prints the insert. */
typedef struct {
    anvil_rotate_mask_t rm;
    anvil_mir_vreg_t base, field;
    size_t members[4];  /* the AND clearing the field in base, then F's instructions in order */
    size_t count;
    size_t insert;      /* the OR */
} anvil_bitfield_insert_t;

/* Whether the target inserts a field so rotated and masked in one
 * instruction. */
typedef bool (*anvil_bitfield_spells_fn)(void *ctx, const anvil_rotate_mask_t *rm);

/* Whether instruction `index` is the first (in order) of a bit-field
 * insert the target spells, its field rotating at least `min_width` bits,
 * with base and field still in their registers at the OR (the members
 * writing nothing) and the OR's result in base's register or, the insert
 * copying base there first, not in the field's.  Needs the register
 * assignment. */
bool anvil_mir_bitfield_insert(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, unsigned min_width,
                               anvil_bitfield_spells_fn spells, void *ctx, anvil_bitfield_insert_t *out);

/* Whether instruction `index` is one of the members of `insert` (none
 * when insert->insert is SIZE_MAX). */
bool anvil_bitfield_insert_member(const anvil_bitfield_insert_t *insert, size_t index);

#endif
