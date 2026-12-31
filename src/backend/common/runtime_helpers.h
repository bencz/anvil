/* The run-time helpers code calls for what a target's instructions lack:
 * 64-bit integer arithmetic in 32-bit registers, 32-bit multiplication and
 * division on a CPU without them, integer/floating conversions, the
 * floating-point arithmetic of a CPU without an FPU, and the atomic
 * operations of a CPU without a compare-and-swap (or on values wider than
 * its compare-and-swap).  Their names belong to the ABI's run-time library;
 * each ABI descriptor points at its table. */
#ifndef ANVIL_BACKEND_RUNTIME_HELPERS_H
#define ANVIL_BACKEND_RUNTIME_HELPERS_H

#include "anvil/anvil.h"

#include <stdbool.h>
#include <stddef.h>

/* How many names the table holds, member by member below. */
enum {
    ANVIL_RUNTIME_HELPER_NAMES = 8 + 2 * 2 * 2 * 2 + 5 + 11 * 2 + 2 + ANVIL_ATOMIC_RMW_COUNT * 3 + 3 + 2 + ANVIL_ATOMIC_RMW_COUNT + 1,
};

/* Names alone, every member a `const char *` or an array of them, which
 * `names` lists one by one (NULL where the ABI names none); the assertion
 * below holds the count to the members. */
typedef union {
    struct {
        const char *mul64, *sdiv64, *udiv64, *smod64, *umod64;
        const char *shl64, *lshr64, *ashr64;
        /* Indexed [unsigned][the integer has 64 bits][the floating value is a
         * double]. */
        const char *int_to_fp[2][2][2];
        const char *fp_to_int[2][2][2];
        const char *mul32, *sdiv32, *udiv32, *smod32, *umod32;
        /* Floating point in general registers, indexed [the value is a
         * double].  The compares return an int: eq and ne zero when equal,
         * lt and le below or at zero when less (above when unordered), gt and
         * ge above or at zero when greater (below when unordered), unord
         * nonzero when unordered. */
        const char *fp_add[2], *fp_sub[2], *fp_mul[2], *fp_div[2];
        const char *fp_eq[2], *fp_ne[2], *fp_lt[2], *fp_le[2], *fp_gt[2], *fp_ge[2], *fp_unord[2];
        const char *fp_extend, *fp_truncate;
        /* Atomic operations on a CPU without a compare-and-swap, indexed
         * [anvil_atomic_rmw_t][1, 2 or 4 bytes]; each returns the previous
         * value. */
        const char *atomic_rmw[ANVIL_ATOMIC_RMW_COUNT][3];
        const char *atomic_cmpxchg[3];
        /* 8-byte atomics (libatomic's): load (pointer, order), store (pointer,
         * value, order), the read-modify-writes (pointer, value, order) return
         * the previous value, compare-exchange (pointer, pointer to the
         * expected value, desired, success order, failure order: strong, with
         * no weak argument, as libatomic and compiler-rt define it) returns
         * whether it stored and leaves the value it found in the expected one.
         * Orders as anvil_runtime_atomic_order numbers them. */
        const char *atomic_load8, *atomic_store8, *atomic_rmw8[ANVIL_ATOMIC_RMW_COUNT], *atomic_cmpxchg8;
    };
    const char *names[ANVIL_RUNTIME_HELPER_NAMES];
} anvil_runtime_helpers_t;

_Static_assert(sizeof(anvil_runtime_helpers_t) == sizeof(((anvil_runtime_helpers_t *)0)->names) &&
                   offsetof(anvil_runtime_helpers_t, atomic_cmpxchg8) + sizeof(const char *) == sizeof(((anvil_runtime_helpers_t *)0)->names),
               "ANVIL_RUNTIME_HELPER_NAMES counts every member of the helper table, each a name, the last atomic_cmpxchg8");

/* libgcc's (and compiler-rt's) names. */
extern const anvil_runtime_helpers_t anvil_libgcc_helpers;

static inline const char *anvil_runtime_int_to_fp(const anvil_runtime_helpers_t *helpers, bool is_unsigned, bool wide, bool is_double)
{
    return helpers->int_to_fp[is_unsigned][wide][is_double];
}

/* A memory order as the atomic routines take it (GCC's __ATOMIC_RELAXED 0,
 * __ATOMIC_ACQUIRE 2, __ATOMIC_RELEASE 3, __ATOMIC_ACQ_REL 4,
 * __ATOMIC_SEQ_CST 5). */
static inline int anvil_runtime_atomic_order(anvil_memory_order_t order)
{
    switch (order) {
    case ANVIL_ORDER_RELAXED:
        return 0;
    case ANVIL_ORDER_ACQUIRE:
        return 2;
    case ANVIL_ORDER_RELEASE:
        return 3;
    case ANVIL_ORDER_ACQ_REL:
        return 4;
    case ANVIL_ORDER_SEQ_CST:
        break;
    }
    return 5;
}

static inline const char *anvil_runtime_fp_to_int(const anvil_runtime_helpers_t *helpers, bool is_unsigned, bool wide, bool is_double)
{
    return helpers->fp_to_int[is_unsigned][wide][is_double];
}

#endif
