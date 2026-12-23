/* va_arg over a va_list that is a plain cursor into argument slots, or a
 * state over a register save area that counts the registers each class
 * has taken: the expansions those ABIs share, parameterized by their
 * rules. */
#ifndef ANVIL_BACKEND_VA_CURSOR_H
#define ANVIL_BACKEND_VA_CURSOR_H

#include "anvil/anvil_internal.h"

typedef struct {
    size_t slot;            /* bytes per argument slot */
    bool right_justify;     /* values narrower than a slot sit at its end (big-endian) */
    /* Whether an aggregate travels by value in slots; otherwise as a
     * pointer to a copy (one slot). NULL: every aggregate by value. */
    bool (*aggregate_by_value)(anvil_type_t *type);
    /* What an aggregate passed by value is aligned to in the slots, the
     * same rule the ABI's caller places it by (NULL: the slot). */
    size_t (*aggregate_align)(const void *user, anvil_type_t *type);
    const void *user;
} anvil_va_cursor_rules_t;

/* Address of the next argument of `type` (a scalar or a sized aggregate)
 * through the cursor stored at `storage` (an i8**), which advances. */
anvil_value_t *anvil_va_cursor_arg(anvil_ctx_t *ctx, const anvil_va_cursor_rules_t *rules, anvil_value_t *storage, anvil_type_t *type,
                                   const char *abi_name, const char *name);

/* va_copy of a cursor va_list (the cursor is the whole state). */
anvil_value_t *anvil_va_cursor_copy(anvil_ctx_t *ctx, anvil_value_t *cursor, const char *abi_name, const char *name);
bool anvil_va_cursor_copy_into(anvil_ctx_t *ctx, anvil_value_t *destination, anvil_value_t *cursor, const char *abi_name);

/* va_copy of a va_list that is a register-save-area state of `state` (a
 * struct the i8* cursor points at): field by field into `destination`, or
 * into a new alloca whose address returns as an i8*. */
bool anvil_va_state_copy_into(anvil_ctx_t *ctx, anvil_type_t *state, anvil_value_t *destination, anvil_value_t *cursor, const char *abi_name);
anvil_value_t *anvil_va_state_copy(anvil_ctx_t *ctx, anvil_type_t *state, anvil_value_t *cursor, const char *abi_name, const char *name);

/* A va_list state that counts, per register class, the argument registers
 * taken, beside the next overflow (stack) argument and the register save
 * area. */
typedef struct {
    anvil_type_t *state;        /* the state struct */
    unsigned count_field;       /* the class's count: an integer narrower than an address, or as wide and of the address's type */
    unsigned overflow_field;    /* i8*: the next stack argument */
    unsigned save_field;        /* i8*: the register save area */
    unsigned registers;         /* the class's argument registers */
    unsigned taken;             /* registers the argument takes; more than one start at an even count */
    unsigned register_bytes;    /* save-area bytes per register */
    unsigned save_offset;       /* the class's first register in the save area */
    unsigned register_skip;     /* the value's byte within its save-area slot */
    unsigned stack_bytes;       /* overflow bytes the argument takes */
    unsigned stack_align;       /* the overflow pointer rounded up to it first; 0: not rounded */
    unsigned stack_skip;        /* the value's byte within its overflow bytes */
} anvil_va_save_area_rules_t;

/* The address of the next argument the rules describe through the state at
 * `state` (a pointer to rules->state), which advances: its save-area slot
 * while the class has `taken` registers left, else the overflow area, after
 * which the class counts as full.  NULL with the context's error set. */
anvil_value_t *anvil_va_save_area_next(anvil_ctx_t *ctx, const anvil_va_save_area_rules_t *rules, anvil_value_t *state);

/* A scalar integer, pointer or floating-point type, or a sized aggregate. */
bool anvil_va_arg_type_ok(const anvil_type_t *type);

#endif
