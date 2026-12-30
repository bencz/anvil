/* Target-independent MachineIR building blocks for aggregates passed or
 * returned by value (BYVAL / SRET parameters).  Target lowerers classify an
 * aggregate with their ABI module and use these helpers to move its parts
 * between memory and argument/return registers.  Only loads, stores,
 * extensions and truncations are emitted, never shifts, so no emitter
 * scratch register is involved. */
#ifndef ANVIL_BACKEND_AGGREGATE_MIR_H
#define ANVIL_BACKEND_AGGREGATE_MIR_H

#include "anvil/anvil_machine.h"
#include <stdbool.h>
#include <stddef.h>

/* Register shape of the target. */
typedef struct {
    unsigned word;          /* general register width in bytes */
    bool big_endian;
    unsigned frame_align;   /* the stack's alignment: a frame object is raised to 8 bytes or, where this is less (not 0), to it */
} anvil_agg_target_t;

/* One register-sized piece of an aggregate.  A general register holds the
 * bytes [offset, offset + size) of the object at bytes [pad, pad + size) of
 * its memory image, so pad = word - size right-justifies a part on a
 * big-endian target; pad is 0 for the usual left-justified image. */
typedef struct {
    bool fp;                /* floating register (4 or 8 bytes) */
    unsigned size;          /* bytes, 1..word */
    unsigned offset;
    unsigned pad;
} anvil_agg_part_t;

/* Address (a word-sized register) of a new frame object of `size` bytes,
 * aligned to `align` and to 8 bytes, or to the target's frame_align where
 * that is less (an `align` beyond the stack's realigns the frame, and
 * value_fits_stack refused one beyond what the target takes). */
anvil_mir_vreg_t anvil_agg_frame_object(anvil_mir_func_t *mir, size_t size, size_t align,
                                        anvil_agg_target_t target);
/* Address (a word-sized register) of frame slot `slot`; ANVIL_MIR_NO_VREG
 * when `slot` is negative (a failed allocation) or on allocation failure. */
anvil_mir_vreg_t anvil_agg_slot_address(anvil_mir_func_t *mir, int slot, anvil_agg_target_t target);

/* A load of `bits` into a new register of class `cls` from base+offset, and
 * a store of `value` there. */
anvil_mir_vreg_t anvil_agg_load(anvil_mir_func_t *mir, anvil_mir_reg_class_t cls, uint16_t bits, anvil_mir_vreg_t base, int64_t offset);
bool anvil_agg_store(anvil_mir_func_t *mir, anvil_mir_vreg_t value, anvil_mir_vreg_t base, int64_t offset);

/* Register width in bits for a part: 32/64 for floating parts, the word
 * width for integer parts. */
uint16_t anvil_agg_part_bits(const anvil_agg_part_t *part, anvil_agg_target_t target);

/* Loads a part from base+offset into a register value (bytes outside the
 * part are zero).  Never reads memory outside the part. */
anvil_mir_vreg_t anvil_agg_load_part(anvil_mir_func_t *mir, const anvil_agg_part_t *part,
                                     anvil_mir_vreg_t base, anvil_agg_target_t target);

/* Stores exactly part->size bytes of a register value to base+offset. */
bool anvil_agg_store_part(anvil_mir_func_t *mir, const anvil_agg_part_t *part,
                          anvil_mir_vreg_t value, anvil_mir_vreg_t base, anvil_agg_target_t target);

/* Integer part [offset, offset + word) of an object of `size` bytes, as laid
 * out in memory (left-justified). */
anvil_agg_part_t anvil_agg_chunk(size_t size, size_t offset, anvil_agg_target_t target);

/* A register classification's parts as anvil_backend_ops_t
 * aggregate_register_parts gives them: 0 when one needs more than one
 * access (an integer part of no natural size, or not at the register's
 * low-order end) or there are too many. */
size_t anvil_agg_register_parts(const anvil_agg_part_t *parts, size_t count, anvil_agg_target_t target, anvil_abi_part_t out[ANVIL_ABI_MAX_PARTS]);

/* Copies `size` bytes using the widest naturally sized accesses. */
bool anvil_agg_copy(anvil_mir_func_t *mir, anvil_mir_vreg_t from, anvil_mir_vreg_t to,
                    size_t size, anvil_agg_target_t target);
/* The same with no access wider than `align` bytes (both addresses are
 * known only to that alignment). */
bool anvil_agg_copy_aligned(anvil_mir_func_t *mir, anvil_mir_vreg_t from, anvil_mir_vreg_t to,
                            size_t size, size_t align, anvil_agg_target_t target);

#endif
