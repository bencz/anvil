# ANVIL IR Optimization

This document describes the IR optimization infrastructure in ANVIL.

## Overview

ANVIL includes a configurable optimization pass infrastructure that operates on the IR before code generation. Optimizations can be enabled or disabled individually, or controlled via optimization levels.

## Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                      User Application                        │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                    IR (Intermediate Representation)          │
│  Modules → Functions → Blocks → Instructions → Values        │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                      Pass Manager                            │
│  ┌──────────┐ ┌──────────┐ ┌──────────┐ ┌──────────┐       │
│  │ConstFold │ │   DCE    │ │ Strength │ │SimplifyCFG│       │
│  └──────────┘ └──────────┘ └──────────┘ └──────────┘       │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                      Backend Registry                        │
└─────────────────────────────────────────────────────────────┘
```

A pass that replaces many values one at a time (CSE, GVN, constant folding,
mem2reg, SROA) keeps an index of the instructions reading each instruction
result (`anvil_opt_uses_t`, `src/opt/use_index.c`): a replacement rewrites
those readers alone and hands them to the new value's list, where
`anvil_opt_replace_uses_in_func` walks the whole function, so a function with
many replacements no longer costs a walk per replacement. The pass registers
each instruction it inserts or whose operands it sets directly. A failed
allocation sets the context's error and empties the index: each replacement
the pass still makes walks the function, the IR stays valid and the pass
reports the error. The def-use snapshot (`anvil_def_use_build`,
`src/analysis/def_use.c`) answers reader questions about IR that does not
change while it is read; the index follows the replacements of the pass that
keeps it, which the snapshot cannot. The two tables share no code: the
snapshot's is sized once and maps a result to its instruction's position, the
index's grows as readers arrive and holds each value's reader list, allocated
through the context so the failure-injection tests reach it. `bench/compile`
times MCC on large csmith functions, the case the index serves.

## Optimization Levels

A pass is enabled at a level when `level >= pass.min_level`, so each higher
level is a strict superset of the one below it.

| Level | Constant | Passes enabled (cumulative) |
|-------|----------|-----------------------------|
| O0 | `ANVIL_OPT_NONE` | None (default) |
| Og | `ANVIL_OPT_DEBUG` | copy_prop, store_load_prop |
| O1 | `ANVIL_OPT_BASIC` | Og + const_fold, dce; code generation makes sibling calls |
| O2 | `ANVIL_OPT_STANDARD` | O1 + simplify_cfg, strength_reduce, dead_store, load_elim, cse, switch-table, tail recursion, inline (small bodies, internal or external and not preemptible, and internal single call sites, within a growth budget per caller; a function on a cycle of calls only at its only call), licm, loop-idiom, closed-form, loop-vectorize; unrolling |
| O3 | `ANVIL_OPT_AGGRESSIVE` | O2 + twice the inlined body sizes (the caller's growth budget stays), vectorize (SLP) |

The two vectorizers create vector operations only where the backend's
`vector_operation_cost` hook accepts them for the CPU model, of widths up to
`anvil_vector_preferred_bytes`: the backend's `preferred_vector_bytes` for
the lane type, or the context's limit where one is set
(`anvil_ctx_set_vector_width_limit`, MCC `-mprefer-vector-width=`), up to the
widest vector the CPU runs.  They weigh every power-of-two width from two lanes
up to it (`anvil_opt_next_vector_width`) and take the cheapest: 32 bytes on x86
with AVX2 (FP lanes with AVX) unless the CPU model's tuning prefers 16, 16
bytes on x86 with SSE2, ARM64 and PowerPC (128-bit vector registers), 0
without a vector unit.  Floating-point vectors follow
`anvil_func_set_fp_vectorization`, on by default (MCC:
`-fno-fp-vectorize` turns it off): lane-wise arithmetic gives the same results
as the scalar loop, the policy exists for exception-flag and denormal
behaviour.  Reductions (a vectorized sum) also need
`anvil_func_set_fp_reassociation`, off by default.  A function that reads the
FP environment keeps its FP compares scalar: the lane compares (and bounds)
of some targets raise the invalid exception on a quiet NaN, where its scalar
compares are quiet.  Inlining copies a callee
only into a caller with the same floating-point policies, so the inlined code
keeps its own; a callee whose floating-point environment is not read
(`anvil_func_set_fp_environment_access`) also goes into a caller that reads
it, where its operations stay in place.  In a function that does not read
the environment (the default), the FP operations that touch it count as pure
(`anvil_opt_fp_environment_free`, `anvil_opt_pure`): LICM may hoist them,
if-conversion its compares, and DCE drops the unused ones, but for
hexadecimal FP, whose exponent overflow interrupts whatever the program
masks.  `fneg` and `fabs` only change the sign bit, which touches no
environment (nor traps in hexadecimal FP): they are pure in every
function.  A callee whose loops must stay loops
(`anvil_func_set_loop_idioms`) goes only into a caller whose loops stay too.

## Available Passes

### Constant Folding (`ANVIL_PASS_CONST_FOLD`)

Evaluates constant expressions at compile time.

**Transformations:**

| Before | After |
|--------|-------|
| `add 3, 5` | `8` |
| `mul 4, 8` | `32` |
| `sub 10, 10` | `0` |
| `and 0xFF, 0x0F` | `0x0F` |
| `load (gep @table, 2)`, `@table` read-only | its initializer's element 2 |
| `(a < b) == 0`, `zext(a < b) == 0` (integer compares) | `a >= b` (the inverse compare; `!= 0` and `== 1` keep the compare) |
| `select c, x, x` | `x` |
| `select c, 1, 0` / `select c, -1, 0` (integers) | `zext c` / `sext c` (`c` itself for a boolean result) |
| `select c, x + 1, x` / `select c, x - 1, x` | `x + zext c` / `x - zext c` (a counted condition is a sum) |
| `select c, 1, zext d` / `select c, zext d, 0` (`d` boolean) | `zext(c \| d)` / `zext(c & d)`: C's `c \|\| d` and `c && d` as values |
| `select x != 0, e, k` / `select x == 0, k, e` (`x` integer) | `e`, when `e` evaluated at `x = 0` folds to `k` through integer operations, a no-wrap add, sub, mul or neg only where its exact result at `x = 0` fits (the fold wraps): `select x != 0, ctlz x, 32` (u32) is `ctlz x` |
| `ctpop`/`ctlz`/`cttz`/`bswap` of a constant | the count (zero counts its width) or the swapped constant |
| `bswap (bswap x)` | `x` |
| `zext(p > q) - zext(p < q)` compared with 0 (`<`, `<=`, `>`, `>=`, `==`, `!=`; both compares signed or both unsigned) | `p` compared with `q` in the same order (unsigned for the unsigned compares): the three-way compare's test |
| `sitofp 7` / `uitofp 7` | `7.0`, rounded to nearest on IEEE 754 targets; under HFP only an exact value (a magnitude below 2^24 for `f32`, up to 2^53 for `f64`) |
| `select (a < b), a, b` and the other orders and predicates of an integer compare of the two arms | `smin a, b` (`smax`, `umin`, `umax`), where the target prices it: always on vectors, on scalars when neither arm is a constant (a clamp keeps its compare for the saturation and range recognizers); `anvil_opt_min_max_of` is the one reader, which the loop vectorizer's min/max reductions share |
| `select x < 0, -x, x` (and `x <= 0`, `x > 0`, `x >= 0` with the arms swapped, 0 on either side, the compare on the value x sign-extends) | `abs x` where the target prices it, else `(x ^ s) - s`, `s = x >> (w - 1)` |
| `bitcast T (bitcast U x)` | `bitcast T x`, or `x` when `x` has type `T` (a function pointer cast back is the function: its call is direct and may be inlined) |
| `fcmp olt v, c` / `fcmp uge v, c` (IEEE 754, `c <= 0`, `v` never ordered below zero) | `false` / `true`, the operands either way round (`fcmp ogt c, v`, `fcmp ule c, v`) |
| `neg (neg x)` | `x` |
| `neg (select c, neg a, k)`, the negation the select's only reader | `select c, a, -k` (each arm a negation or a constant) |

A load at a constant offset from a read-only global the module defines (not
weak or common, which another definition could replace), or from a string
literal, is the value its initializer holds there: through array elements,
struct fields and a union's member down to one scalar of the load's type (an
integer of its size), or a string's byte. A load across two scalars, or one
reinterpreting a scalar, stays.

A value is never ordered below zero (a NaN, `-0.0` or more) when it is a
constant that is not negative, `fsqrt`, `fabs` or `uitofp` of anything,
`x * x`, a sum or product of two such values, `fma(a, b, c)` whose `c` is
one and whose `a` and `b` are the same value or both such values, or
`fpext`/`fptrunc` of one (rounding keeps the sign; a product with `-0.0` is
a zero, `0 * inf` a NaN), looked through to a depth of six. A quotient is
not (`x / -0.0` is `-inf`). A domain test before a square root's library
call (`x < 0`) then folds away for a sum of squares. The fold needs IEEE
values (`anvil_fp_format_is_ieee`, z/Architecture included); HFP targets
keep every such compare.

**Algebraic Identities:**

| Pattern | Result |
|---------|--------|
| `x + 0` | `x` |
| `x - 0` | `x` |
| `x * 0` | `0` |
| `x * 1` | `x` |
| `x / 1` | `x` |
| `x % 1` | `0` |
| `x & 0` | `0` |
| `x & -1` | `x` |
| `x & x` | `x` |
| `x \| 0` | `x` |
| `x \| x` | `x` |
| `x ^ 0` | `x` |
| `x ^ x` | `0` |
| `x - x` | `0` |
| `x - (x & c)` | `x & ~c`: the AND keeps a subset of `x`'s bits, so nothing borrows (`n - n % 8`, the end of a loop's whole vector steps; `fold_masked_difference`) |
| `x << 0` | `x` |
| `x >> 0` | `x` |
| `(x << a) << b`, `(x >>u a) >>u b` (constants below the width w) | `x << (a + b)`, `x >>u (a + b)`; `0` when `a + b >= w` |
| `(x >>s a) >>s b` | `x >>s min(a + b, w - 1)` |
| `(x >> c) << c` (either right shift), `(x << c) >>u c`, the first shift read nowhere else | `x & (-1 << c)`, `x & (-1 >>u c)` (`fold_shift_chain`; a first shift read elsewhere stays, and the shift back may fold into its reader's operand) |
| `((x >> a) & m) << b` (either right shift r, constants below the width) | `x & (m << b)` when a is b; otherwise `(x r (a - b)) & (m << b)` or `(x << (b - a)) & (m << b)` where the AND and the right shift have no other reader (`fold_masked_shift`) |
| the chains above with a bitcast between integers of the width before the second shift (a signed value shifted up as unsigned; `anvil_opt_integer_reinterpretation`) | the same, of a bitcast of x; where a is not b, the bitcast too has no other reader |
| `(x + c1) - c2` (any of `+`, `-`) | `x + (c1 - c2)`, or `x` when the constants cancel (modulo the width; no-wrap kept when both had it and the constant fits) |
| `c op x`, op commutative (`anvil_opt_commutative`) | `x op c`: the constant on the right, where strength reduction and the targets' immediate forms look |
| `sext(sext x)`, `zext(zext x)`, `sext(zext x)` | one extension of `x` (`sext` of a `zext` is the `zext`: its top bit is clear); `zext(sext x)` stays |
| `trunc(trunc x)` | one truncation of `x` |
| `trunc(ext x)` | `x` at its own width and type, `trunc x` narrower, `ext x` wider (`fold_cast_chain`) |
| `gep T (gep S p, c...), 0, j...`, the inner indices constant | `gep S p, c..., j...`: `a[1][2]` one offset from `a` (`fold_gep_chain`; a variable inner index keeps its own GEP, which LICM and loop strength reduction may share) |

**Comparison Folding:**

| Pattern | Result |
|---------|--------|
| `x == x` | `true` |
| `x != x` | `false` |
| `x < x` | `false` |
| `x <= x` | `true` |
| `x > x` | `false` |
| `x >= x` | `true` |

### Dead Code Elimination (`ANVIL_PASS_DCE`)

`src/opt/dce.c`. Mark and sweep: the instructions that must run mark the
definitions they read, transitively, and every unmarked instruction is
removed. Cycles die too: a PHI that only its own update reads, such as a
loop-carried sum nobody uses after the loop.

**Rules:**
- Roots: instructions without a result (stores, branches, returns), calls that
  may write memory, trap, unwind, not return or be observable
  (`anvil_opt_call_kept`; one that only reads memory goes when unused),
  divisions (they may trap), floating-point operations of a function that
  reads the floating-point environment (but hexadecimal FP compares, which
  touch nothing) or computes in hexadecimal FP (but its compares), atomics,
  and loads, unless the load is not volatile and either its whole range lies
  inside a static alloca or a global that exists (not a weak declaration),
  so it cannot fault, or a later load of the same address in its block, with
  nothing effectful between them, faults wherever it would; a store there
  does too on a target whose protection has no write-only access
  (`anvil_arch_info_t.writes_imply_reads`: x86 and SystemZ; ARM64 permission
  overlays, POWER protection keys and Book E pages can allow writes without
  reads), so `*p = (u8)(*p | 0x1ff)` stores 255 and reads nothing there.
  While DCE runs the later access stays; a pass removing it afterwards (dead
  stores) moves the fault as it already does for stores
- NOP instructions (left by other passes) are always removed
- Every allocation precedes the sweep, which allocates nothing

**Example:**

```
Before:
  %1 = add %a, %b      ; used
  %2 = mul %a, %c      ; NOT used
  %3 = sub %1, %d      ; used
  ret %3

After:
  %1 = add %a, %b
  %3 = sub %1, %d
  ret %3
```

### Strength Reduction (`ANVIL_PASS_STRENGTH_REDUCE`)

Replaces expensive operations with cheaper equivalents.

**Transformations:**

| Before | After | Condition |
|--------|-------|-----------|
| `x * 2` | `x << 1` | Power of 2 |
| `x * 4` | `x << 2` | Power of 2 |
| `x * 8` | `x << 3` | Power of 2 |
| `x * 16` | `x << 4` | Power of 2 |
| `x / 2` | `x >> 1` | Unsigned, power of 2 |
| `x / 4` | `x >> 2` | Unsigned, power of 2 |
| `x % 2` | `x & 1` | Unsigned, power of 2 |
| `x % 8` | `x & 7` | Unsigned, power of 2 |
| `x / 8` (signed) | `(x + ((x >> 31) & 7)) >> 3` | Signed, power of 2 (bias rounds toward zero) |
| `x % 8` (signed) | `x - ((x + ((x >> 31) & 7)) & -8)` | Signed, power of 2 (the biased value with its low bits cleared) |
| `x / 10` (unsigned) | `umulh(x, 0xCCCCCCCD) >> 3` | Any other constant, where the target prices `UMULH` |
| `x / 10` (unsigned 32-bit) | `trunc((zext x * 0xCCCCCCCD) >> 35)` | A multiplier below 2^32, where words widen for nothing in 64-bit registers (`anvil_arch_info_t.narrow_results_zero_extended`) |
| `x / 7` (signed) | `q = smulh(x, m) + x; q >>= 2; q += q >>u 31` | Any other constant (`|d| >= 2`), where the target prices `SMULH` |
| `x % d` | `x - (x / d) * d` | As the division |
| `trunc i32 (x % c)`, `\|c\| <= 2^31` | an exact truncation (no-wrap): the remainder fits |
| `phi i32 [k, trunc-exact x]` read only by `sext i64` | `phi i64 [k, x]` | Only where the wide type fits the target's word |
| `cmp t, u`, `t` an exact truncation of `x` | `x` against `u` extended by `t`'s signedness (a constant widened) | An order only where `x`'s type has `t`'s signedness |
| `a % b` with `a / b` in its block | `a - q * b`, `q` the division's | Divisor not constant; a division after the remainder moves up when no call lies between (the remainder traps for the same divisors) |
| `a * b + c` (FP) | `fma(a, b, c)` | `anvil_func_set_fp_contraction` and a target FMA |
| `x * 2.0`, `2.0 * x` (f32, f64; a vector of them times a splat of 2.0 where the target adds its lanes) | `x + x` | An IEEE format (`anvil_fp_format_is_ieee`): both round the exact `2x` alike in every mode, overflow alike, keep a zero's sign and quiet a NaN operand, so the value and the exceptions match; after the contractions, which keep `x * 2.0 + c` one FMA |
| `lo <= x && x <= hi` | `(x - lo) u<= hi - lo` | Constants `lo <= hi` (an i1 `and` or the select forms); a narrow load `x` below |
| `x < lo \|\| x > hi` | `(x - lo) u> hi - lo` | Constants `lo <= hi` (an i1 `or`); a narrow load `x` below |
| either form on a narrow load `x` | `ext(x) - lo`, wider than `x` | One extension right after the load for all its checks: one there already, to any width up to the word's, or a new one to the word (the load extends for nothing, the offset needs no wrap to `x`'s width, two checks of the load merge, and an extension the code reads anyway needs no copy) |
| `(x - lo) u<= s \|\| (x - (lo + k)) u<= s` | `((x & ~k) - lo) u<= s` | `k` one bit, both ranges inside one block of `2k` values below `k` (the letters of ASCII, `k = 32`) |
| `select(x < lo, lo, select(x > hi, hi, x))` | `select(m < lo, lo, m)`, `m` the inner select | See below |
| `ext(a) == ext(b)`, `sext(c) != C` | `a == b`, `c != C` | Extensions of one narrow type; a constant within the extended value's range |
| `x + c == k`, `x - c != k` | `x == k - c`, `x != k + c` | Integer constants, modulo the width; the compare is the sum's only reader (`fold_offset_equalities`) |
| `sext(a) < sext(b)` / `zext(a) u< zext(b)` | `a < b` / `a u< b` | The extension's kind matches the order, and the narrow type's signedness too |
| `zext(a) < zext(b)` (signed) | `a u< b` | Unsigned narrow values (a zero-extended signed type stays wide: its type does not hold the unsigned order) |
| (the compare rows above) | | One rule for the narrow order and constant, `anvil_narrow_compare_order` and `anvil_narrow_compare_constant` (`src/core/op_info.c`), which the printers' storage compares also use (`anvil_mir_isel_storage_compare`) |
| `gep T p, x + c` | `gep T (gep T p, c), x` | One index, exact at its width: pointer-wide or no-wrap (`anvil_memory_index_term`, shared with alias analysis); the bytes of `c` fit |
| `gep T p, trunc w` | `gep T p, w` | No-wrap (exact) truncation; `w` pointer-wide, or narrower with the index's signedness |
| `trunc w < n`, `ext(trunc w)` | `w < ext(n)`, `w` | No-wrap (exact) truncation; the other side a constant, another exact truncation or a value extended once where it is defined; a compare only where it holds for the wide type (an order compares by its type's signedness, which the truncation may change) and every reader of the truncation is a compare that folds too (both wide sides of one type) or an extension back, so the truncation dies (a narrow view also read elsewhere keeps its compares narrow: both values live would cost a register copy each, as after a widened loop whose narrow counter goes on into an outer loop) |
| `(x >> 24) \| ((x >> 8) & 0xff00) \| ((x << 8) & 0xff0000) \| (x << 24)` | `bswap x` | An `or` (or a `trunc` of one) whose bytes are each one byte of a 2-, 4- or 8-byte source, in reverse order: shifts by whole bytes, whole-byte masks, disjoint ors, extensions and integer reinterpretations (a 16-bit swap computed in `int`); the target computes the swap natively (`anvil_bit_operation_native`) |
| `p[0] \| p[1] << 8 \| p[2] << 16 \| p[3] << 24` (bytes) | `load p` (little-endian target), `bswap (load p)` (big-endian) | An `or` whose low 2, 4 or 8 bytes are each one byte loaded from consecutive addresses of one root and index (`anvil_memory_indexed_offset`), in ascending or descending order, zero above them (then the load's zero extension); the loads (1, 2 or 4 bytes, not volatile) in the `or`'s block with nothing that may change memory from the first to it; the CPU takes integer accesses at any address (no `anvil_arch_info_t.aligned_access_bytes` for it) and, in the order opposite to its own, computes the swap natively, which the lowering makes a byte-reversed load where the target has one (`lwbrx`, `LRV`, `movbe`). Each block is searched from its end, so the widest assembly is taken whole; the loads it reads are erased with the bytes they assembled (`erase_unread_bytes`), the new load reading each of their bytes |
| `(((x - ((x >> 1) & m1)) ...) * 0x01..01) >> (w - 8)` | `ctpop x` | The SWAR population count at 32 or 64 bits, its masks derived from the width; where `ctpop` is native |

The select row (`chain_clamp`) takes two selects on one value x, each
testing x against a constant of x's type and signedness (either way round),
the inner choosing between x and a constant B (on either arm), the outer
holding the inner on either arm. Where the outer test has no other reader
and answers alike for B and for every x the inner select replaces (those x
all inside its range, B too, or all outside it, B too), it tests the inner
select instead: x's last reader is then the inner select, and a clamp is
two compares and two conditional moves without a copy of x.

The GEP rows give accesses at constant distances from one index the same
index (`t[k]`, `t[k - 1]`), the constant in a base of its own as LICM splits
an invariant term (`anvil_opt_split_gep`): loop strength reduction then makes
them one stream at constant displacements, and a base that stays an indexed
address is computed once, outside the loop.

Division by a constant uses the Granlund-Montgomery reciprocal with the magic
numbers of Hacker's Delight (10-1 signed, 10-2 unsigned with the "add"
fix-up) at the operand width. It needs the high half of a product
(`UMULH`/`SMULH`), so it applies only where the backend's cost hook prices
that operation for the type (`ANVIL_VECTOR_SHAPE_SCALAR`): 32 and 64 bits on
x86-64, ARM64, 64-bit PowerPC and z/Architecture (a signed 64-bit quotient
from z14, which has `MGRK`), 32 bits on i386 and ppc32; S/370 and S/390
price it only for a signed 32-bit quotient (`MR`, they have no logical
multiply), and their division costs less (below).
It also has to cost less than the division it replaces: a plan of the
steps (their operations only, nothing built) is weighed in the cost hook's
units (each multiply at the target's multiply-high price, a cast nothing,
any other step and the multiplier constant one each) against
`anvil_backend_ops_t.division_cost` (`anvil_ctx_division_cost`; a target
that does not price division always takes the reciprocal), and the steps
are built only for a division that goes. A quotient whose remainder on the
same operands is in its block is weighed as that remainder (the
reciprocal's quotient steps serve both, and one division gives both where
the target's lowering shares it). The pass finds the function's remainders
by a constant once, indexed by their dividend, before it rewrites
anything, so a remainder reduced first still pairs with its quotient and
the two decide alike in either order. x86, ARM64, PowerPC and
z/Architecture price division in cycles (tens) and take the reciprocal;
S/370 and S/390 price `DR` in instructions, as their `MR` row is, and keep
it (`arithmetic_optimization_regression` `division_pricing`,
`reciprocal_allocation_failures`; `division_threshold_regression`, a test
backend priced between a quotient's reciprocal and its pair's, where the
pairing decides).

### Copy Propagation (`ANVIL_PASS_COPY_PROP`) - Og+

Replaces uses of copied values with the original value, enabling further optimizations.

**Transformations:**

| Before | After |
|--------|-------|
| `y = x + 0; z = y + 1` | `y = x + 0; z = x + 1` |
| `y = x * 1; z = y * 2` | `y = x * 1; z = x * 2` |
| `y = x & -1; z = y` | `y = x & -1; z = x` |

**Recognized Copy Patterns:**
- `x + 0`, `x - 0`, `x | 0`, `x ^ 0` → copy of x
- `x * 1`, `x / 1` → copy of x
- `x & -1` → copy of x
- `x << 0`, `x >> 0` → copy of x
- a PHI that takes one value, ignoring itself (`phi(x, x)`, or `phi(x, self)`
  in a loop the value only flows around) → copy of x (`anvil_opt_phi_single_value`,
  shared with mem2reg)

The dead copy instructions can then be removed by DCE.

### Store-Load Propagation (`ANVIL_PASS_STORE_LOAD_PROP`) - Og and O1

Replaces a load that immediately follows a store it reads with the stored value.
Load elimination forwards every such store as well, so from O2 on, where it
runs, `anvil_pass_manager_set_level` leaves this pass disabled (an explicit
`anvil_pass_manager_enable` still runs it).

**Example:**

```c
// Before
*p = x;
y = *p;  // Load from same address
z = y + 1;

// After
*p = x;
z = x + 1;  // Load eliminated, y replaced with x
```

What a load reads from an earlier access is one rule for this pass and
load elimination (`anvil_opt_forward_plan`, `src/opt/load_elim.c`): the
access's value when it covers the load exactly with the same type, or, for
an integer access, the bytes an integer load covers inside it
(`anvil_memory_within`), shifted down by the target's byte order
(`anvil_arch_info_t.endian`) and truncated, or reinterpreted for an integer
of the same size and other signedness: `u.whole = v; u.half[1]` is
`trunc(v >> 32)` on a little-endian target and `trunc(v)` on a big-endian
one, a constant folds.  A non-volatile fill of a constant byte and size
gives an integer load it covers that byte in each of its bytes.

**Benefits:**
- Eliminates redundant memory accesses
- Enables further optimizations (constant propagation, CSE)

**Limitations:**
- Only analyzes within a single basic block
- Requires store and load to be adjacent (no intervening instructions)

### Dead Store Elimination (`ANVIL_PASS_DEAD_STORE`)

Removes stores, and non-volatile copies, moves and fills of a constant size,
whose bytes nothing reads before later writes cover them on every path from
them, or before the function returns from their stack object
(`src/opt/dead_store.c`).

**Example:**

```c
// Before
*p = 1;  // Dead store
if (c) x = x + 1;
*p = 2;

// After
if (c) x = x + 1;
*p = 2;
```

From the write, the pass searches forward over the blocks (at most
`ANVIL_OPT_PATH_SEARCH_BLOCKS`, 64, and `ANVIL_OPT_PATH_SEARCH_INSTRUCTIONS`,
1024, instructions, the budgets load elimination's join search shares). A path
ends at a later write that covers every byte of the first
(`anvil_memory_covers`: one pointer value, or one base and index value at
constant offsets, so also a wider write at another pointer value), or, for a
stack object, at a return, after which nothing can read it. Every path must
end so before:

- an instruction that may read the bytes (`anvil_memory_instr_touches`): a
  load the alias facts do not keep apart, with the accesses' alias classes
  for the write and the later load (`anvil_memory_alias_class`), a block
  operation that reads them (`anvil_memory_block_touches`), a call that may
  read them or through which their state may be seen (an escaping effect,
  `ANVIL_OPT_CALL_ESCAPES`), an atomic operation;
- an instruction through which control may leave with the write visible to a
  handler or a caller: a trap or a fault, an unwind, a call that may not
  return, an observable effect (`anvil_opt_instruction_effects`), a
  floating-point exception, a stack allocation (`anvil_opt_may_leave`, which
  load elimination's added loads share);
- a cycle (an edge to a block no later in reverse postorder, which every path
  back to where the write's address values may be computed anew takes): the
  path may never end. In a stack object the search goes on past it as a write
  of the whole object that nothing covers, to a return.

The covering write must not fault where the first did not: its destination is
exactly the bytes the first wrote or cannot fault (`anvil_memory_cannot_fault`:
inside a stack object, or a global other than a weak declaration), and so is a
copy's or a move's source; otherwise a handler could see the first write gone.
A copy or a move whose own source may fault stays (no later write gives that
fault). A first write whose destination may fault moves its fault to the
covering write, which writes those bytes, so nothing between them may change
memory or leave, and it never ends at a return.
A stack object that only the function's own accesses reach
(`anvil_memory_hidden`: no address based on it is stored, passed, returned or
converted) is seen by no call, handler or caller: calls, atomics and the ways
out do not keep a write to it, and a load reads it only through an address
based on it (`anvil_memory_based_on`).

The pass visits the writes from the last in reverse postorder back, so a copy
it removes no longer reads the writes before it.

**Limitations:**
- One write must cover the first: several narrower writes that together cover
  it do not.
- A load or another access that may fault keeps a write to visible memory
  before it (the model in which a handler may see memory at a fault).

### Redundant Load Elimination (`ANVIL_PASS_LOAD_ELIM`)

Eliminates redundant loads from the same memory location when the value hasn't changed.

**Example:**

```c
// Before
x = *p;
y = *p;  // Redundant load
z = x + y;

// After
x = *p;
z = x + x;
```

`src/opt/load_elim.c`. A load takes the value an earlier load or store left
at its address (the forwarding rule above) earlier in its block or in a
dominating one, when every path between them preserves it: no volatile
access, no store that may alias (by address, or by alias class for the
store and the later load, `anvil_memory_alias_class`), no call that may
write it or is observable, no atomic operation. One query answers whether an
instruction may read or write a location, `anvil_memory_instr_touches`
(`src/analysis/alias.c`): loads and stores (a masked one by its whole vector,
without classes), block operations, calls and atomics, with the classes
applied between a write and a later read; the calls that touch every location
(observable ones here, escaping ones for dead stores and the SLP vectorizer)
and whether a volatile access does are its parameters. Dead stores, LICM's
promotion and the SLP vectorizer ask it as well. Nothing writes a read-only global
(`anvil_memory_read_only`, through any address arithmetic, PHIs and
selects), so stores and calls never invalidate a load of one. A load the
pass adds (below) carries no alias class: it may run where the load it
serves would not.

At a join (R44) the pass searches back from the load's predecessors through
the blocks that leave the memory as it entered them, up to 64 blocks
(`JOIN_SEARCH_LIMIT`) and 1024 instructions (`JOIN_SCAN_LIMIT`), to the
accesses that give the value; the address's own definition, the top of the
entry block or of a block with an unreachable predecessor, and a block the
load's block dominates end a path without one. The last is a cycle back
through the load: a value a loop carries back to its own load is LICM's
scalar promotion (Loop-Invariant Code Motion, below), which also gives the
loop's exit stores and the closed forms that remove it. Where every
predecessor's paths end in such accesses (availability, the largest
solution, so a loop the value crosses without touching it keeps it), PHIs
merge the values at the joins on the way and the load reads the PHI of its
block: after `if (c) *p = x + 1; else *p = y * 2` a read of `*p` takes the
PHI of the two sums, without loading again. Only scalar loads merge (PHIs
carry no aggregates). The load's address is one SSA value whose definition
dominates the load's block and lies above every block searched, so it holds
one address on all those paths; an access gives the value when its address
is that value or the same base and index values at a constant offset
(`anvil_memory_within`), which the address's definition reads, so they are
defined above it too. Where one predecessor has no such value, a load at its
end provides it (partial redundancy elimination) when that predecessor goes
to the load's block alone and is not dominated by it (a loop's header keeps
its load rather than carry the value around the loop), and nothing before
the load in its block may trap or leave the function
(`anvil_opt_may_leave`: a faulting access, a division that may trap, a call
that may not return, a floating-point exception, a stack allocation), unless the address cannot fault
(`anvil_memory_cannot_fault`): the added load runs only where the removed
one did. PHIs that merge one value are dropped before any is linked, a group
of PHIs that take only each other and one value besides included (the joins
of a cycle with two entries), and every PHI, forwarding step and added load
is allocated before the IR changes (an allocation failure leaves the
function as it was and fails the pass). The merge is made only when it runs
fewer instructions than the load (`merge_pays`), each edge into a join
counted alike, as nothing tells how often each runs: the load ran once per
edge into its block; the merge runs the forwarding shifts (a truncation
reads the low part of its operand's register), the added load, and the PHIs'
copies, one on each edge whose incoming value is a constant, is defined in
the PHI's own block (around a cycle), is read past the join or feeds another
PHI, two where the edge leaves a block with several successors, which the
copy splits with a jump. Incoming values live together (one read where
another is defined, before the join) cannot all take the PHI's register: one
takes it and the edges of the others copy. Which one is the register
allocator's choice, which may copy on an edge a jump must split, so the rule
counts the dearest outcome, the value whose edges cost least taking the
register. The scans that tell where a value is read share the search's
instruction budget; past it a value counts as read. After `if (a[0] > a[1])
swap(a[0], a[1])` the first value merges with one copy when the path without
the swap reaches the join through a block of its own, and the second, whose
values the first PHI takes, is loaded again; when the test's block goes
straight to the join (as in sort3), the copy could split that edge and both
stay loads. A rejected merge frees what it made. The value found at a
block's start serves the later loads of the same address there or below it,
so a second load reuses the PHIs of the first.

What a call may touch (`anvil_memory_call_touches`) follows its effects
(Call Effects, below): nothing it neither reads nor writes, and when its
callee touches only memory based on its arguments
(`anvil_func_set_argument_memory_only`, or inferred) only the objects its
pointer arguments point into, so `fill(&a)` leaves a global `b` and another
stack object alone (two
different global variables or allocas never overlap; an argument based on a
parameter or a loaded pointer may point anywhere).

The alias facts every pass asks (`anvil_memory_alias`, `src/analysis/alias.c`)
describe an address as a root object plus a constant offset and at most one
index. Constant offsets from one root decide by their ranges; two addresses
based on two different objects, each a global variable or a stack allocation,
never alias, whatever their indexes, as pointers keep their object's
provenance through address arithmetic, PHIs and selects (doc/IR.md):
`anvil_memory_object` walks a root that is a PHI or a select through every
incoming value to one object (row pointers an outer loop steps through two
global arrays, after inlining and loop strength reduction), and the loop
vectorizer tests no overlap at run time between streams of two objects;
anything else (a pointer parameter, a loaded pointer) may alias. Where the
addresses leave the answer open and no known overlap of their ranges decides
it, the accesses' alias classes do for a store and a later load
(`anvil_memory_alias_class`, API.md): a load does not read what a store of a
disjoint class wrote. Load elimination asks it for the stores between a
value and its load; LICM's promotion for a store and a load of the cell
(never two stores, and with the cell's class only when all its accesses
share one); closed forms for each cell's store and the other cell's load;
dead-store elimination for the write and each later load; the loop
vectorizer for a stream it only reads and a stream it stores through, when
each of the first's loads precedes every store of the second in the body
(the vector code keeps that order for every copy's lanes, so it moves only
those loads above stores of earlier iterations): no run-time overlap test then.
A field of one class read in a loop of stores of another thus leaves the loop.
The SLP vectorizer moves stores up across other stores and loads, so classes
never apply there. Whether a function only reads the object a
pointer addresses (`anvil_memory_only_read`: every use of it and of the
addresses computed from it is pointer arithmetic, a load's address, a block
copy's source, a block compare's operand or a call's by-value argument) lets
the code generators read a by-value argument in the caller's copy
(doc/BACKENDS.md, "Aggregates by value in memory").

### Common Subexpression Elimination (`ANVIL_PASS_COMMON_SUBEXPR`)

Identifies and eliminates redundant computations by reusing previously computed values.

**Example:**

```c
// Before
a = x + y;
b = x + y;  // Same computation
result = a * b;

// After
a = x + y;
result = a * a;
```

**Features:**
- Tracks binary arithmetic and bitwise operations
- Recognizes commutative operations (`x + y` == `y + x`)
- Local CSE within basic blocks
- Calls that write nothing and are not observable
  (`anvil_opt_call_repeatable`), up to five arguments: the same callee with
  the same arguments returns the same value again. One that reads memory is
  reused within its block until something may change memory it reads
  (`anvil_opt_changes_call_memory`: a store or a block write there,
  volatile or not, an atomic, a volatile load or compare, a call that writes
  or is observable); GVN reuses across blocks
  only calls that read no memory. Forgetting such a call moves the entries
  after it in the expression table back over its slot (backward-shift
  deletion) instead of leaving a hole that ends later lookups, so which
  calls merge never follows the table's slots, which come from where
  values live in memory

**Supported Operations** (from `src/opt/cse.c`):
- Arithmetic: `ADD`, `SUB`, `MUL`, `SDIV`, `UDIV`, `SMOD`, `UMOD`
- Bitwise: `AND`, `OR`, `XOR`, `SHL`, `SHR`, `SAR`
- Comparisons: `CMP_EQ`, `CMP_NE`, `CMP_LT`, `CMP_LE`, `CMP_GT`, `CMP_GE`,
  `CMP_ULT`, `CMP_ULE`, `CMP_UGT`, `CMP_UGE`, and `FCMP` (in a function
  that reads the binary floating-point environment, only with no observable
  call between, which may clear the flags the second compare raises)

Commutative operations recognized for normalization: `ADD`, `MUL`, `AND`, `OR`,
`XOR`, `CMP_EQ`, `CMP_NE`.

### Loop-Invariant Code Motion (`ANVIL_PASS_LICM`) - O2

`src/opt/licm.c`. An instruction in a loop whose operands are all defined
outside it moves to the loop's preheader (created when one is missing and
something can move) when it is speculatable (`anvil_opt_speculatable`):
integer arithmetic, compares, selects, casts, address arithmetic, rotates and
shifts by a constant below the width, `fneg` and `fabs`, and the other
floating-point operations of a function that does not read the
floating-point environment and computes in binary FP, and hexadecimal FP
compares in any function. Divisions, loads and the other floating-point
operations of a function that reads it or computes in hexadecimal FP stay
in the loop. A call with invariant arguments leaves it when it
returns the same value each time (it writes nothing, is not observable, and
the loop writes nothing it may read) and either need not run where it is
(`anvil_opt_call_kept`: it cannot trap, unwind or fail to return) or runs first
on entry: in the header, after nothing but PHIs and speculatable
instructions, so the preheader runs it where the first iteration did. A call
that may trap in the body of a loop tested at the top stays (that needs the
loop rotated, P4). An address `gep p, a + b` with
`p` and `a` invariant splits into `gep (gep p, a), b`, so the invariant part
leaves the loop: exactly when the index is pointer-wide, or narrower and
without wrap (the GEP extends each index in its signedness, and then
`ext(a + b) = ext(a) + ext(b)`). The sum is the last index; the other indices
must be invariant too (an array global's element, `gep [N x T] @g, 0, a + b`,
becomes `gep T (gep [N x T] @g, 0, a), b`). The split is not made when a
reader of the sum other than such GEPs keeps it (the add stays in the loop,
and the split would only keep one more register live across it); when every
reader is a GEP of the loop that splits over it (`t[k + j]` and
`(t + s)[k + j]`), each splits, and the loop keeps one base per GEP instead of
the bases, `a` and the sum. Nor is it made when the base is a global with
constant indices and `a` is a constant (a constant address, which the access
folds or rematerializes). A C matrix indexed `i * n + j` in `int` then reaches
the loop vectorizer as `row[j]`. Likewise `gep T (gep T p, b), a` with `p` and
`a` invariant, `a` no constant (a displacement the access takes) and `b` not
invariant swaps into `gep T (gep T p, a), b` when every reader of the inner
GEP is such a step (each GEP extends its own index, so the steps commute
exactly): `p + a` is computed once before the loop, as for an inner loop's
bases `(t + s)` derived from an outer index. The preheader is created for a
split or a swap too. The reader rules of splits and swaps read a def-use
snapshot (`anvil_def_use_build`) built on first use in a sweep and dropped at
its end: a split or a swap only adds readers to values those rules weigh for
profit, and each listed reader is checked for what it reads now, so the
snapshot stays conservative and the pass near linear in the number of
accesses. Codegen preparation runs the whole LICM pass again after late loop
strength reduction (when LICM is enabled and streams were made): hoisting of
every speculatable instruction, splits and swaps, and scalar promotion with
its mem2reg and copy propagation, so that a stream's first address in an
inner loop's preheader, `gep (gep X, k), start`, takes its invariant start
once before the outer loop; DCE then drops what it leaves unread.

Scalar promotion: a cell the loop reaches through one address from outside
it lives in a register, in one of two ways (`anvil_memory_instr_touches`
decides what the other accesses of the loop may touch):

- written back: no other access may read or write it (`anvil_memory_alias`
  says NO, or the alias classes do for a store and a later load, never for
  two stores), and no call may trap, unwind, fail to return or be observable
  (`ANVIL_OPT_CALL_ESCAPES`). The loop's stores go to a stack slot; a flag
  records a store, and each exit edge writes the value back only when the
  flag is set, as a store the program did not make would be a data race.
- in place: no other access may write it, with the classes for the cell's
  loads, and no call is observable (it may synchronize with a write
  elsewhere). The loop's loads read the slot; its stores stay where they
  are and write the slot as well, so memory holds the cell's value wherever
  the loop leaves or another access reads it, and a trap or a call that
  does not return sees it too. A cell the loop only reads takes this way
  (`for (i = 0; i < *n; i++) s += a[i]` loads `*n` once), and so does one
  that loads and stores beside a read that may overlap it (a counter
  `hits++` beside `data[i]`), as clang's promotion keeps the store.

The load before the loop takes no alias class (it may run where the loop's
would not), and a write-back keeps the class of the cell's stores only when
they all share one. Its type is one mem2reg keeps in values
(`anvil_opt_scalar_type`). The loop has no atomic or volatile access; the
entry block must have no predecessors (mem2reg's condition) and not head the
loop. Loading the cell before the loop must not fault: its range lies inside
a known object other than a weak declaration, whose address may be null
(`anvil_memory_cannot_fault`), or the header (run on every entry) accesses
it whenever the header starts (`anvil_opt_runs_from_block_start`, shared
with load elimination: nothing ahead of the access may leave the function,
`anvil_opt_may_leave`, as a call that may trap, unwind or not return, a
fault, a trap or a stack allocation does; with `guard(); s += *p;` or
`d = a / b; s += *p;` the program may leave before reading `*p`, so the load
stays in the loop). Its value goes to the slot, loaded in the preheader;
mem2reg then turns the slots into values. It runs, with copy propagation,
right after each promotion, so an enclosing loop sees the cell's accesses
around the inner loop as its own in the same run. A cell that only the body
reaches (`for (...) *p += x;` through a pointer) is not promoted: that would
need the loop rotated so that its body runs on entry.

### Closed Forms (`ANVIL_PASS_CLOSED_FORM`) - O2

`src/opt/closed_form.c`. A loop of a header and one body block, where the
header tests a counter against zero and the body steps it by one toward zero.
Modulo its width the counter always gets there after T steps: T = c for
`c - 1`, T = -c for `c + 1`. The body may only add invariants to the other
PHIs (`v + k`), set them to invariants, or add invariants to cells (a load, the
add, a store at an invariant address). It then runs what one closed form does
once: `v + k * T`, `*p + k * T`. The body becomes that form with the counter
set to zero, so the header's next test leaves. The loop is entered, and the
cells written, exactly when they were before. Inside the loop the counter is
read only by the test and its step, and each PHI only by its update; after the
loop they hold their final values. Updates of cells keep their order, so equal
addresses accumulate alike, and cells that may partly overlap keep the loop
(by address, or by alias class for each cell's store and the other cell's
load).
The arithmetic wraps: no-wrap steps stay exact, and the closed form gives the
same final value. It runs after LICM, whose scalar promotion has turned the
cells the loop tests into PHIs. A tape machine's `while (t[k]) { t[k - 1] +=
3; t[k]--; }` becomes `t[k - 1] += 3 * t[k]; t[k] = 0`.

The counter may also step by a bit operation that empties it: `c & (c - 1)`
clears its lowest set bit (T = `ctpop c`), `c >> 1` (logical) shifts out its
highest (T = w - `ctlz c`), `c << 1` its lowest (T = w - `cttz c`). These
forms apply where the target computes the count natively
(`anvil_bit_operation_native`); elsewhere the loop is cheaper than the
generic count. `for (n = 0; x; x &= x - 1) n++` becomes `n = ctpop x`.

### Loop Idioms (`ANVIL_PASS_LOOP_IDIOM`) - O2

`src/opt/loop_idiom.c`. A loop of a header and one body block that only
fills or copies memory, one element per pass, becomes block memory
operations (doc/IR.md, "Block Memory Operations") at the end of its
preheader, and its header then branches to the exit: `for (i = 0; i < n;
i++) a[i] = 0` is a fill of `a` by `n` elements (none when `n` is not
positive), `while (n--) *d++ = *s++` a copy. The loop is a counted loop
(`anvil_opt_counted_loop`, `src/opt/loop_utils.c`, the counted-loop record
meant for every loop pass; the others keep their own matchers for now,
doc/REVIEW.md R32): its header has only PHIs, pure work and the test of an
induction variable against an invariant, and every header PHI is an
induction variable stepped by a constant in the body. The tests it counts
(`anvil_opt_counted_trips`) are `<`, `u<`, `!=` and, with a constant
below the type's maximum, `<=`, `u<=` for a step of +1; the mirrored ones
for -1; `!=` for a pointer, and `u<` going up or `u>` going down through a
pointer-wide `ptrtoint` (`p < end`). The trip count is zero when the loop
is not entered; a pointer's distance divides by its step in bytes (a shift
for a power of two, else an unsigned division, exact for `!=`), and a step
must lie within the pointer's signed range.

The body holds at most four non-volatile stores, pure instructions and the
loads that feed them, each read once. A stored value is a fill when it is
the same bytes every pass: an invariant `i8`/`u8`, or a constant integer,
null pointer or +0.0 whose bytes are all one byte (`-0.0`, `0x01020304`
and invariant wider values stay loops; `anvil_opt_replicated_byte` gives
the bytes). A copy stores a load. Each address is a stream: a pointer
induction variable at a constant offset, or a GEP of an invariant base whose
one variable index (`anvil_memory_variable_index`) is an induction
variable, directly or through a pointer-wide extension that sees its values
in order (a no-wrap step of the extension's signedness, or the loop's own
test of that signedness bounding the index). A stream advances by its
element's size, up or down, and each access is a whole element (integers
other than `i1`, pointers, `f32`, `f64`). Different stores, and a copy's
source and destination, must lie in different objects
(`anvil_memory_alias` of their origins: the pointer's start or the GEP's
base) or the source must be read-only; a copy within one object at a known
distance is a move where each element is read before a store could reach
it (the source above the destination going up, below it going down) and a
copy at no distance, the other way round it repeats a pattern and stays a
loop. Each operation starts at the lowest address its stream reaches (the
last pass's going down; for a loop that never runs the first pass's, so the
routine takes an address of the object even for no bytes, as C's routines
require), its size the trip count times the element's size, its alignment
the store's and the load's.

The rewrite makes every value first (the trip count, the sizes, the
addresses from the induction variables' starts, the final values), then
inserts them, gives each header PHI its final value and only the preheader's
edge, turns the header's branch into the exit's and unlinks the body: the
loop is gone and the PHIs hold what it left. An allocation failure before
that leaves the loop whole. It runs after LICM, whose hoisting gives the
invariant bounds and values, and before closed forms and the vectorizer,
which would otherwise take these loops. A function opts out with
`anvil_func_set_loop_idioms(func, false)`, as a front end's freestanding or
no-builtin mode does when its block operations become calls of the library
routines it may not assume (MCC: `-fno-builtin`, `-ffreestanding`).

### Complete Unrolling (`ANVIL_PASS_UNROLL`) - O2

`src/opt/unroll.c`. A loop whose trip count is proven and small becomes
straight code: one copy of its blocks per iteration, the first reading the
values that enter the loop and each later one the values the previous
copy's latch passes back. The loop has one latch and one exit edge, which
leaves from its header (a `for` or `while` loop) or from its latch (a
`do`-`while` loop, a test after the body). The exit's compare reads an
induction (a header PHI stepped by a constant) or its next value against a
limit; the start and the limit fold to constants. The step may be direct
(`i + c`, `i - c`) or done on the counter widened and truncated back
(`trunc(zext(i) + c)`, `trunc(sext(i) - c)`: a narrow C counter promoted to
`int`), which is the same modulo its width. A loop that leaves from its
header runs its header once more, last, on the final counter, for the
values the loop's readers take after it. The two loops runtime unrolling
makes are left alone (a known trip count past the limit gives the copies'
loop a few known rounds).

A loop with loops inside unrolls only when every inner loop unrolls in each
copy: their starts and limits fold once the enclosing inductions are the
copy's constants, through up to 8 levels of integer operations (a
triangular nest, `j` from `i + 1`, or `j <= i`). The outer loop goes first;
integer operations whose operands are constants in a copy fold while it is
made, so each copy's inner loop has constant bounds when its turn comes.
At O3 the SLP vectorizer (`ANVIL_PASS_VECTORIZE`) then sees the straight
code.

Limits: at most 8 iterations per loop, and the copies of the whole nest
within 128 instructions. A call to a function the inliner may bring (its
definition final) counts as that function's body: the pipeline inlines
after unrolling, and a loop of calls unrolled first would grow again with
each inlined copy, past the budget and past the pipeline's iteration limit
as each copy's inner loops unroll in turn. Every copy (blocks, PHIs, instructions,
terminators) is made outside the function before the loop is replaced.
Larger counted loops are unrolled partially at run time
(`ANVIL_PASS_RUNTIME_UNROLL`).

### Loop Strength Reduction (`ANVIL_PASS_LOOP_STRENGTH`) - O2+

`src/opt/loop_strength.c`. In a loop whose induction variable steps by one,
an address `gep T base, i, ...` with a loop-invariant base and a `T` whose
size no scaled index absorbs (not 1, 2, 4 or 8) becomes an access through a
pointer that starts at `gep T base, start` and advances one `T` in the
latch, so no multiply runs per iteration. Indices narrower than a pointer
are extended by their signedness; the rewrite needs the header's `i < n`
(signed or unsigned as `i` is) to show the index cannot wrap in the body.
A narrow IV stepped by a constant or by a loop-invariant no-wrap amount is
widened first. After the pipeline (`anvil_opt_loop_strength_late`) streams
also replace indexes that fold where the target's accesses advance their
base and either nothing else reads the IV (it is rebuilt after the loop
from a stream) or only the loop test does on a target with counter branches
(`anvil_arch_info_t.counter_branches`: the IV is left a pure counter, PowerPC
CTR, SystemZ BRCTG); counted loops then count to zero. The printers count a
loop in the counter register when its counter steps by one to zero, up or
down, whatever other exits the loop has (counted loops with breaks;
doc/BACKENDS.md, `anvil_mir_counter_loops`). A stream of such a
loop starts at `&B[s]` where counting to zero rebased its base to `&B[n]` and
the count starts at `s - n` (`0 - n` for `s = 0`, which x86 and PowerPC
print as one negation; closed forms and runtime unrolling build their
negated counts as negations, `anvil_opt_make_difference`) or that
difference reinterpreted (an unsigned index counts in a signed count;
pointer-wide, so the address is the same), not at `&B[n] + (s - n)`
(`rebase_origin`). Pointers advancing in
lockstep (two or more header PHIs stepped by the same count of elements of
one size, each start a pointer to its element, read in the loop only as
addresses or through a constant displacement the target folds) become
`p0 + i` over one index of elements where that size's scaled index folds
into the access (`anvil_opt_index_scale_folds` over
`anvil_arch_info_t.index_scales`: x86 for 1, 2, 4 and 8 bytes, the
mainframes for bytes only, as their index is unscaled) and no access
advances its own base: one add per iteration for all of them (a pointer also
read through a constant displacement qualifies where the target folds that
displacement: `anvil_ctx_indexed_displacement`, the backend's
`indexed_displacement` hook). ARM64 and PowerPC keep the pointers and their
update forms. Where no stream is made, addresses at constant distances from one
index through invariant bases of one family (t[k] and t[k - 1]) share the
first base, `gep T (gep T b0, i), c`, when the hook says the distance folds
into an indexed access (x86; SystemZ within its displacement range): the
loop keeps one base register. An address a constant number of elements from
a stream's base joins that stream at a displacement, whether or not a stream
of its own would pay. Late, an index that is the pointer-wide IV times a
constant s (a multiply, a left shift or `i + i`: `out[2 * i]`, `out[2 * i +
1]`, `a[3 * i + 2]`) also becomes a stream advancing s elements, where the
accesses advance their base and do not fold that scaled index (scaled by
sizeof(T) * s: ARM64 and PowerPC; x86 folds `(%r,%i,2)`); address arithmetic
is modular, so the product may wrap. A stream starts where its advancing
access reads it at offset 0: on a target that advances a base after the
access, the last access (`sturb [p, #-1]` then `strb [p], #2`); on one that
advances it before, the first, where the advance moves down to, with the
addresses derived from the stream (constant GEPs, pointer casts) that it
needs.

### Loop Tables (`ANVIL_PASS_LOOP_TABLE`) - O2

`src/opt/loop_table.c`. A loop (after complete unrolling, also O2) that
computes from constants one integer per iteration and stores it to
base[iteration], with no loads, calls or other stores, runs at compile time;
its values become a read-only table the store copies from. A stored value
the loop does not compute (a constant, as when known bits fold the load of a
table of one value) is left alone. The table is an internal global named
after the function and the loop (`anvil_opt_add_internal_global`, which adds
a number when a symbol already has the name; the switch tables are made the
same way, and the vectorizer's lane tables too, one per lane type and count
in a module, `lanes.i32x8` and the like, reused by every loop that needs it). One run tries every loop over
one loop analysis (a tabulation adds instructions, never blocks); a
tabulated loop loads its values, which leaves it alone.

### Runtime Unrolling (`ANVIL_PASS_RUNTIME_UNROLL`) - O2

`src/opt/runtime_unroll.c`. A loop of a header and a body, with a small body
(16 instructions at most, no calls) and a counter i of 32 or 64 bits stepped
by 1 or -1, whose header test compares i with a limit n defined before the
loop, runs a loop of U body copies per test first, then the original loop
for the remaining iterations. The tests taken: `i != n` (either step);
`i < n`, `i <= n` stepping up and `i > n`, `i >= n` stepping down, signed
or unsigned, in either operand order and branch polarity.

The trip count is computed once, in the counter's width: n - i0 (i0 - n
stepping down), one more for `<=` and `>=`, and 0 when the loop is not
entered (a select on the test of i0). The copies' loop counts u from
-(trips >> log2 U) up to zero, its test the trip test: fewer than U
iterations make no round and go on to the original loop, which runs the
rest (a short loop pays the shift, the negation and that test). Each copy
reads the previous one's carried values; a value stepped by a constant c is
v + k*c in copy k, and a value affine in it (sums, differences, products
and left shifts by constants, and addresses `gep T b, x` or an array
row's element `gep [N x T] b, 0, x` with a pointer-wide x of that form)
is copy 0's value plus its scale times k*c, so the copies of an access
share one address with offsets (signed constants: copies stepping down
address below copy 0, whatever the index's signedness). A copy's step
v + k*c is no_wrap when the original step is, or when v is the counter and
the test is strict in the counter's signedness (an inclusive limit may be
the type's last value, which the original loop wraps past); an unsigned
value stepped down never is (its add of a negative constant carries). The
original loop is entered with the values the copies leave. A stepped value enters in closed form instead
(v0 + rounds * U*c, computed before the copies' loop, without no_wrap: the
product may wrap where the value it reaches fits) on a target whose
accesses advance their own base (`anvil_arch_info_t.address_increments`):
the copies' counter is then unread after their loop, which late loop
strength reduction needs to turn the addresses it indexes into pointer
increments; and on every target inside a loop that does not change i0 and
n, so the whole setup leaves the enclosing loop.

U follows the unroll policy below for the body's cost (its instructions
other than GEPs, conversions and the counter's step, which fold into their
readers or are loop control), halved while a known trip count is below 2U.
A loop is left alone when the values the copies keep would not fit the
target's registers (`anvil_ctx_register_count`, general and vector; an
integer wider than the registers takes one per word, a 64-bit value two on
i386 and PPC32): the carried values and the copies' counter, the stepped
values' closed forms where the remainder is entered with them, two of a
copy's own as wide as the body's widest value, the invariants the loop
reads, and the values live across the loop (defined in a block
dominating it, read after its exit before they are defined again); and
while its body still holds an instruction nothing reads (the earlier loop
passes see the loop again once DCE has run: a counter left only indexing
addresses counts to zero first). One run takes every such loop
(`anvil_opt_rewrite_loops`). Both loops' headers are marked, and the
blocks the inliner and complete unrolling copy keep the marks
(`anvil_block_copy_marks`: cold, vectorized, unrolled, a vector loop's
remainder), so an inlined remainder, which runs fewer than U iterations,
is not unrolled again. A scalar loop the vectorizer leaves for a narrower
epilogue (`remainder_trips`) is not taken.

### Unroll Policy

`anvil_opt_unroll_policy` and `anvil_opt_unroll_factor`
(`src/opt/loop_utils.c`) decide partial and runtime unrolling from the CPU
model's loop costs (`anvil_cpu_loop_costs`, a column of the CPU table in
`src/core/cpu_table.c`, each value with its source): the loop buffer (the
micro-ops a loop may hold and still be replayed without fetching and
decoding it again; LLVM's `LoopMicroOpBufferSize` where it has one) and the
issue slots a correctly predicted taken branch leaves empty (its bubble in
cycles times the issue width). From them and the target's
`counter_branches`:

- control: the loop control's instructions per iteration, a step and a
  branch on it (2), or a counter branch alone (1);
- budget: the instructions the copies and their control may reach, the
  loop buffer, or 48 (under 200 bytes of code) without one;
- overhead: control plus the taken branch's slots;
- limit: the largest power of two up to 8 at which copies of the smallest
  body (2 instructions) fit the budget.

A body of cost C gets the fewest copies U, a power of two (the rounds of
the unrolled loop are a shift), at which the control costs at most an
eighth of the unrolled iteration and the copies span 24 instructions
(U * C >= max(7 * overhead, 24)), while U is within the limit and U * C +
control within the budget; U = 1 leaves the loop alone. The eighth, the
span, the budget of 48 and the limit of 8 are tuning, not CPU facts: the
span keeps a small body unrolling where the control is cheap (a counter
branch after which a taken branch leaves no slot, as on the G3), and the
measurements behind them are in doc/REVIEW.md R240.

| Target | CPU models (loop buffer, slots) | Limit | Copies of a body of 4, 6, 10 |
| --- | --- | --- | --- |
| x86-64 | generic, x86-64-v2 to v4, Nehalem to Ivy Bridge (28, 0) | 8 | 4, 4, 2 |
| x86-64 | Core 2 (18, 0) | 8 | 4, 2, 1 |
| x86-64 | Haswell to Rocket Lake (50, 0); Golden Cove and later (72, 0); Zen 3 (96, 0), Zen 4 and 5 (108, 0) | 8 | 8, 4, 4 |
| x86-64 | Nocona, Zen, Zen 2, Sierra Forest, Clearwater Forest (0, 0) | 8 | 8, 4, 4 |
| x86-64 | K8, K10 (0, 3); Bulldozer, Piledriver (0, 4) | 8 | 8, 4, 4 |
| i386 | i386 (0, 4); i486 (0, 2); Pentium Pro to III, Athlon (0, 3); K6 (0, 2) | 8 | 8, 4, 4 |
| i386 | Pentium, Pentium MMX, Pentium 4 (0, 0) | 8 | 8, 4, 4 |
| ARM64 | generic, every architecture level, Cortex-A57 to X925, Neoverse (16, 0) | 4 | 2, 2, 1 |
| ARM64 | Ampere1, 1A, 1B (32, 0) | 8 | 4, 4, 2 |
| ARM64 | Apple M1 to M4, Oryon (0, 0) | 8 | 8, 4, 4 |
| ARM64 | Cortex-A53, A55 (0, 2); A510, A520 (0, 3) | 8 | 8, 4, 4 |
| PPC32 | G3, G4, G4e (0, 0) | 8 | 8, 4, 4 |
| PPC32 | 601 (0, 3), 603 (0, 2), 604 (0, 4), e500mc, 440, 476 (0, 2) | 8 | 8, 4, 4 |
| PPC64, PPC64LE | 970, POWER4, POWER5 (0, 4); POWER6, e5500, e6500 (0, 2); POWER8 to Power11 (60, 2) | 8 | 8, 4, 4 |
| PPC64, PPC64LE | POWER7 (40, 2) | 8 | 8, 4, 2 |
| S/370, S/390, z/Architecture | S/370 to z900 (0, 1) | 8 | 8, 4, 4 |
| z/Architecture | z990, z9, z10 (0, 2) | 8 | 8, 4, 4 |
| z/Architecture | z196 to z17 (0, 0) | 8 | 8, 4, 4 |
| m68k | 68000 to 68060, CPU32, ColdFire (0, 1) | 8 | 8, 4, 4 |

The x86, ARM64 and m68k rows count a step and a branch (control 2); PowerPC and
the mainframes branch on a counter (control 1). Clang 23 at -O2 unrolls
crc32's byte loop (a body of about 6) twice on generic x86-64, Core 2 and
Sandy Bridge, four times on Haswell, Skylake, Ice Lake, POWER7 to POWER9
and z10 to z16, eight times on Alder Lake, Zen 3 and Zen 4, and not at all
on i386, ARM64, 32-bit PowerPC, the 970, POWER10, K8, Zen, Zen 2,
Bulldozer, the Atoms and Silvermont: it unrolls only where it has a loop
buffer size or a target rule, and fills it. ANVIL unrolls on every model,
stopping once the control is an eighth of the iteration and the copies
span 24 instructions, and more where a taken branch idles the front end.

### Loop Vectorization (`ANVIL_PASS_LOOP_VECTORIZE`) - O2

`src/opt/loop_vectorize.c`. An innermost counted loop

```
header: %i = phi [%start, preheader], [%i + 1, body]
        br (%i < %n | %i u< %n | %i != %n), body, exit
body:   straight-line lane-wise arithmetic over base[..., %i] accesses
```

gets a vector copy (`vec.header`/`vec.body`, vectors of the element type)
that runs while a whole vector of iterations remains; the rest (the
remainder) runs one of three ways, the cheapest for the CPU (below). The
preheader computes the vector end and the conditions for the vector loop
(below) and branches past it to the original loop when one fails or the trip
is too short for one vector iteration (`start != end`, joined with the
overlap and alignment checks; a nonempty trip as the only condition selects
the start for the end instead, so the guard branches on one compare where
the joined form would build two truth values and their AND), so a short trip
pays neither the broadcasts and accumulator identities (`vec.setup`, the
vector loop's own preheader) nor the streams' setup; `vec.join` resumes the
original loop from the start or from the vector index, its accumulators from
their start values or the reduced vectors. The vector index's step and the
body copies' offsets (`i + k * lanes`) are no-wrap where the scalar step is,
or where `i < n` (or `i u< n`) bounds the loop: the index stays below the
vector end, which lies between the start and `n`, and an order compares by its
type's signedness. Loop strength reduction then widens the index and makes its
accesses streams or a count to zero, with no extension per iteration. Accesses
are GEPs whose last index is the loop index (or its extension) and whose other
operands are invariant, so consecutive iterations are adjacent. Invariant
operands become one `splat` in `vec.setup`. Streams that are stored through
and whose distance is unknown (not two objects, not ordered by their alias
classes, above) are checked once in the preheader: when two
first-iteration addresses are closer than one vector (and not equal), the
vector loop is skipped. Every operation's legality and cost come from
`vector_operation_cost`; the pass knows no target. The width is chosen per
loop: each width up to the preferred one at which every operation runs is
priced (`vector_costs`), and the one whose vector loop, setup and remainder
cost least wins, the narrower on a tie (`choose_width`). The alignment tests
of early exits and searches, the protection-block check and the displacement
folds of body copies use the chosen width.

The remainder, fewer iterations than one vector step, runs as

- the original scalar loop, entered with the vector index;
- a masked tail (`build_tail`): after the vector loop (`vec.exit`), while
  iterations remain, one vector iteration (`mask.body`) of `min(rest, lanes)`
  lanes whose loads and stores are `masked_load` and `masked_store` with that
  count, or with a lane mask (the count splatted and compared with the lane
  numbers, a constant table) where the target takes only a mask. A reduction
  keeps its accumulator's lanes past the count with a select on the lane mask
  (a widening accumulation or a dot product adds zero there instead), so a
  loop with reductions builds the mask whatever the access form. The lanes
  past the count compute on the zeros their loads give (no integer division
  runs in lanes; an FP operation there may raise flags the scalar loop would
  not, which the IR does not observe and FP vectorization permits). The
  copies of an interleaved loop are combined lane by lane first. The tail's
  join (`mask.join`) reduces the accumulators and resumes the original loop
  through `vec.join` at `n`, where it runs no iteration; where the loop's
  exit starts with no PHI and has no other entry, and no header value but
  the index and the reductions is read after the loop, the join goes to the
  exit instead (PHIs there, `vec.done`, merge the index and the reductions
  from the scalar loop and from the tail), and the scalar loop runs only when
  the vector loop did not (its guard failed). A loop of mixed widths (below)
  takes no masked tail;
- a vector epilogue at a narrower width: the original header is marked with
  `remainder_bytes` and `remainder_trips` (the most it may run), and the
  next round vectorizes it at that width at most, priced over 0 to that many
  trips, with a remainder of its own chosen the same way. The epilogue takes
  the vector loop's overlap and alignment verdict (`remainder_checked`, kept
  only while the pass runs) instead of checking again: a narrower vector
  reaches less far, and the vector loop's end keeps the streams aligned.
  Its setup is priced as its entry instead (`LV_EPILOGUE_ENTRY`: its end and
  trip test run on every call, iterations left or not). A loop of mixed
  widths takes no epilogue.

Each is priced over the trip counts the loop may run, each as likely
(`vector_total`): the constant count; for an epilogue, 0 to its
`remainder_trips`; for an open search (below) resuming a position its
enclosing loop carries, 4 (`resumes_position`: its start, through integer
casts, is a PHI that its own final index reaches again through PHIs, integer
casts and constant steps, as in a partition's scans or a tokenizer's scan of
the next token, whose entries share one range; a counted loop's limit bounds
each entry, a loop over chunks); otherwise an assumed 64 plus 0 to one step
less one (an open search: 64). Widths are compared at the assumed 64 alone
(`trip_range`'s `widths`): over each width's own range a wider vector would
be priced on longer loops with a larger remainder, and Haswell's byte and
halfword sums ran at 128 bits. The
masked tail's price (`price_tail`) is the vector body with the masked access
forms (`anvil_vector_shape_cost`, the count in the `UNIFORM` shape, the mask in
`LANES`), the mask build where the target needs one, the reductions'
selects, the lane count, the remaining count's update and the back edge (its
copy and jump), and the accesses' addresses (the index scaled once, each base
added: a masked access takes its address in a register, R251); the target's
cost hook prices each form for the CPU, so a CPU whose masked stores are slow
(microcoded) prices them high and takes an epilogue or the scalar loop
instead. The scalar remainder is priced by its iterations alone, its loop's
entry not counted (R259). A header with no remainder left is marked
`vectorized` so later runs leave it alone; runtime unrolling leaves an
epilogue's header alone too.

A compare's zero extension in the body (`count += a[i] > 0`, which the
select folds of constant folding and of if-conversion make of
`if (a[i] > 0) count++`) is read as `select(compare, 1, 0)` while the loop is
planned, and put back when it stays scalar; a lane select of the constants 1
and 0 is the mask (all ones where the compare holds) and 1, of -1 and 0 the
mask itself, and an add of `mask & 1` subtracts the mask instead (a mask lane
is 0 or -1), so a conditional count is a compare and a subtract per vector.
A select between two invariants of the lanes' own type is a lane.
An absolute value is a lane operation; of narrow lanes C widened by a sign
extension too (`(short)abs(x)` of a `short`: the low bits of `|sext(x)|` are
the lane's wrapping absolute value), not of a zero extension. It is priced as
the target's lane form, else as the `(x ^ s) - s` sequence the shared lowering
writes in its place (`anvil_opt_abs_lanes_cost`, one form choice with that
lowering).

A loop whose lanes change width (`int32 c[i] = a8[i] * 3 + b16[i]`,
`c16[i] = (short)(a32[i] + b64[i])`, `f[i] = (float)d[i]`), which the
single-width plan refuses, is planned again with mixed widths
(`choose_mixed`): one block, no accumulators, no early exit. Each iteration
of the vector loop runs `lanes` of the narrowest lane type. A value whose
lane type is k times as wide is k vectors (parts) of `lanes / k` lanes, part
p holding lanes `p * lanes / k` onwards; each access loads or stores its
parts at consecutive addresses. Streams of one element size are checked as
in a single-width plan, over the widest stream's bytes; two of different
sizes move apart or together every iteration, so the check asks that their
whole ranges, from the first address to the one at the limit, do not meet.
A cast of an invariant left in the body keeps the loop scalar. A cast
becomes the lane conversion steps the target prices (`plan_conversion`): a
conversion at one width (`LANES`), each part's low and high halves into
lanes twice as wide (`WIDEN_LOW`/`WIDEN_HIGH`), or two parts into lanes half
as wide (`NARROW`). Integer resizes go one width at a time; a conversion
between integers and FP of different widths is priced
both ways (resize the integers, then convert at one width; or convert while
widening or narrowing one step) and the cheaper is taken. The width is
chosen as for one lane type, with every part holding at least two lanes.
Integer minimum/maximum (`smin`...), `fneg` and `fabs` are lane operations
in both plans; a minimum or maximum of operands extended the same way runs
in the narrow lanes, as C's promoted comparisons do (signed becoming
unsigned for zero extensions), so narrow min/max reductions keep their
lanes where the target forms scalar `smin`.

A sum of extended lanes into a wider accumulator (`int s += a8[i]`,
LV_ACCUM) becomes `accum_zext`/`accum_sext` on the narrowest accumulator
lanes at least as wide as the scalar sum that the target takes (wider lanes
wrap to the same low bits; `choose_accumulator`), reduced after the loop.
A sum of products of two extended lanes (`s += a8[i] * b8[i]`, `a[i] * a[i]`;
the product is LV_DOT, as is a bitcast changing only its signedness, C's
products summed into an `unsigned`) becomes `dot_zext`, `dot_sext` or
`dot_zext_sext` (factors swapped for a sign- by zero-extended product). The
factors may be loaded with different signedness (`unsigned char` by
`signed char`) when their extensions feed only dot products
(`extended_for_dots`): the extensions carry the signedness. Where the
accumulator is four times as wide as the lanes, the factors may instead be
widened (`widen_low`/`widen_high` of their extension) into halves twice as
wide, multiplied by the twice-as-narrow form `dot_sext` (or `dot_zext` for
two zero-extended factors), whichever the target prices cheaper
(`halved_dot_cost`): x86 multiplies bytes so through `pmaddwd`.

An integer accumulator updated by `add`, `and`, `or`, `xor` or `mul` starts
the vector loop from the operation's identity (0 for `add`, `or` and `xor`,
all ones for `and`, 1 for `mul`) in every lane
and is reduced after the loop by `reduce_add`, `reduce_and`, `reduce_or`,
`reduce_xor` or `reduce_mul` (a wrapping product, as the scalar loop's), then
combined with the start value. A product needs the target's lane multiply
and its reduction (`vector_operation_cost`; the targets' forms are in
doc/BACKENDS.md); elsewhere the loop stays scalar.

A loop with accumulators whose body is one small block runs two copies of the
vector body per iteration (interleaving), each with its own accumulators,
combined after the loop: the next copy's additions do not wait for the
previous one's. It does so when every accumulator starts from its operation's
identity (not min/max) and the copies' accumulators and temporaries fit the
target's vector registers (`anvil_ctx_register_count`, the backend's
`register_count` for the CPU, the architecture's `num_fpr` without one); the
vector trip count is then a multiple of twice the lanes. Loops without
accumulators interleave where the CPU has 16 general registers or more, or
where the copies' accesses fold the displacement.

An *open search* has no trip test: its header reads one stream and leaves on
a comparison of the element, as in a scan for a terminator or a delimiter in
any language:

```
header: %i = phi [%start, preheader], [%i + 1, latch]
        %x = load base[%i]; %c = cmp %x, %k
        br %c, latch, exit
latch:  br header
```

A loop walking a pointer instead (`p = phi [base, p + 1]`, read through `p`)
first becomes `base + i`, where the target compares vectors of the element.
The vector loop has no end; it runs until a vector holds a leaving lane, then
resumes the scalar loop at that vector, which finds the exact element. It
reads only aligned vectors, from the one holding `base[start]`: an aligned
vector lies within one protection block (`access_fault_granularity` at least
the vector size), and that block holds an element the scalar loop would read,
so the vector loop faults only where the scalar one would. The first vector's
lanes before the start are masked off (lane numbers, a constant vector,
compared with their count); the mask is a loop-carried value, all lanes after
the first vector. The vector loop runs when the start is element-aligned and
`start - off` does not wrap the index, otherwise the scalar loop runs alone.
Only one read-only stream, no stores and no accumulators.

### Known Bits and Value Ranges (`ANVIL_PASS_KNOWN_BITS`) - O2

The analysis is `src/opt/value_facts.c` (`anvil_opt_value_facts`,
`opt_utils.h`), one facility every pass can query. For every integer value
it records which bits are known zero and which known one, and the value's
unsigned and signed bounds (`anvil_int_facts_t`). The parts tighten each
other after every rule, so they never disagree and no rule is written twice:
bits bound both orders, an order whose range keeps one sign bounds the
other, and the bits the unsigned bounds share above their first difference
are known. Facts with an empty range mark a value that cannot occur where it
is asked about (a path that cannot run).

The rules:
- bits: AND, OR, XOR, NOT, NEG, ADD and SUB, MUL (the low bits both operands
  know, the trailing zeros added; a square has bit 1 clear), truncations and
  extensions, shifts by constants, unsigned remainders by powers of two,
  bit counts and byte swaps, bitcasts between integers of one width, ABS (a
  clear sign bit keeps the operand's facts, otherwise its low zeros and
  lowest one survive);
- bounds: ADD, SUB and NEG (exact where both ends of the range wrap alike,
  clamped to the type's range for a no-wrap operation), MUL and squares,
  UMULH, divisions and remainders (a divisor range excluding zero; MIN / -1
  taken as MAX), shifts by any count below the width, AND and OR, the
  saturating operations, extensions and truncations (an exact truncation
  keeps its source's range), CTLZ and CTPOP between their least and
  greatest counts;
- compares become constants where the operands' facts decide them;
- PHIs and selects join their incoming facts; a select's arms are narrowed by
  its condition (`x < 10 ? x : 10` is at most 10), and an arm the select
  computes from the compared value is evaluated on that value so narrowed
  (`x < 0 ? -x : x` with a no-wrap negation is not negative);
- a load from a read-only global the module defines (not weak or common)
  through GEPs that step over whole elements of the loaded type reads one
  element, whatever its indices, so it has the bits and bounds every element
  shares (up to 4096 elements; a table of nibbles reads values below 16).

The solution is optimistic: every value starts unreached and sweeps in
reverse postorder join new facts in until nothing changes. A PHI whose facts
keep changing widens the bounds that moved to its type's limits after two
changes (its low bits stay) and gives up after six, or at once past 24
sweeps, and any value still changing past 48 sweeps gives up, so the sweeps
end; two narrowing sweeps then recompute the facts widening forced, and what
they feed, from the others, which takes back what widening lost (`for (i =
0; i < 100; i += 3)` gives `i` 0 to 102). The sweeps after the first visit
only the values whose operands changed; when those settle, one sweep over
every value checks the fixpoint (a guard's operands change the facts of the
values it guards without being their operands), sparse sweeps following
while it changes anything. A function without a cycle needs one sweep, and
one that widens nothing no narrowing. A pass that asks about a few values
solves only what they read (`anvil_opt_value_facts_for`: their operands and
the conditions of the guards and edges refining them, every other value
unknown); jump threading asks so.

Facts come from dominating branches as well (correlated values). The guard
of a block is the condition on its only incoming edge from outside the
region it dominates (its other predecessors are back edges): a two-way
branch's condition and outcome, a switch case's value, or a switch's default
(the selector is none of the cases, which narrows its range where cases sit
at its ends). A value's facts where a block runs are its own facts refined
by the guards on it that dominate the block, the 16 nearest (each value's
guarded blocks are kept in dominator-tree order, each with the nearest one
dominating it, so a query is a binary search and a walk of at most 64
records up that chain; a dominator-tree numbering,
`anvil_dominator_tree_build` in `src/analysis/cfg.c`, answers that in
constant time): a compare with another value narrows one side by
the other's facts, through added or subtracted constants, extensions and a
mask compared for equality, and through ANDs, ORs and negations of
conditions (`c - '0' u< 10` puts `c` within `'0'` to `'9'`). Each
instruction's facts are computed from its operands' facts where it runs, so
they hold wherever the value is read. A PHI reads each incoming value on its
edge, refined by the branch or switch case that takes it.

The pass rewrites, with the operands' facts where the instruction runs:
- a value whose facts are one constant becomes that constant, and a
  branch's or select's condition the facts where it is read decide becomes
  that constant (`if (x > 10) { if (x > 5) ... }`; a switch table's clamp of
  a selector its range keeps in the table goes);
- a signed division or remainder of a dividend known non-negative by a
  positive constant becomes the unsigned one between bitcasts, which
  divides by a multiply of the high half without the sign fix-ups (`if
  (n < 0) n = -n; n / 10`, with C's negation no-wrap);
- an add, sub or mul whose exact result the operands' facts keep in its
  type's range becomes no-wrap, which the extension distribution and the
  counter widening of strength reduction read;
- an operation wider than the target's word (`anvil_arch_info_t.word_size`:
  register pairs, run-time calls for division) whose operands' facts fit
  the word in the operation's signedness: a compare compares the
  truncated operands, a division, remainder (not `MIN / -1`) or a multiply
  whose product fits is done in the word and extended (a 64-bit `udiv` of
  two 32-bit values on i386, PPC32 and the SystemZ targets with 32-bit
  registers (S/370, S/370-XA, S/390) calls no `__udivdi3`); 64-bit targets
  keep every operation.  Strength reduction leaves these narrowed forms:
  it distributes an extension over a no-wrap operation, and widens a
  compare of exact truncations, only to a type that fits the word;
- a signed operation whose operand is known non-negative becomes its
  unsigned form: `sar` → `shr`, `sdiv` by 2^k → `shr` by k, `smod` by 2^k
  → `and` with 2^k − 1 (`if (x < 0) return; x / 4` shifts); a `sext`
  stays, since the loop passes (counter widening, closed forms, streams,
  the vectorizer) read an extension matching its source's signedness, and
  becomes a `zext` in codegen preparation;
- an AND whose constant clears only bits already known zero is replaced by
  its operand;
- an extension of a truncation, `zext(trunc x)` or `sext(trunc x)` back to
  `x`'s type, is `x` when the bits the truncation dropped (for `sext`, from
  the narrow sign bit up) are known zero: a C `unsigned short` divided and
  promoted again needs no new zero extension;
- a switch whose default edge the selector's facts rule out (every value a
  case, `switch (x & 7)` with eight cases) takes as its default the block
  of a case strictly inside the cases' range (so a switch table keeps its
  span), the block most cases reach, and drops the cases to that block, so
  a switch table needs no clamp; blocks only the old default reached go;
- `((x >> k) & m) << k`, the shift right logical or arithmetic, is
  `x & (m << k)` where `m` fits the `width - k` bits the shift right
  leaves.

Then the demanded bits (`src/opt/demanded_bits.c`,
`anvil_opt_demanded_bits`): the bits of each integer value some reader
observes, solved backward from the readers that observe whole values
(stores, calls, returns, compares, divisions, addresses). An AND reads of
its operand the bits the other operand's facts do not clear, an OR the
bits they do not set, except where this operand's facts fix the bit as
well (then both operands stay demanded there, so whichever fact a rewrite
relies on is at a bit its owner's readers observe, while no redirect below
has changed those readers); XOR passes the demand
through, a shift by a constant moves it, an add, sub, mul or negation
reads every bit up to the highest demanded one, an extension or
truncation the bits it keeps, a select's arms and a PHI's incoming values
what their result's readers read. A no-wrap reader reads its operands
whole: its flag, and the facts drawn from it, hold of the whole values.
With it the pass rewrites:
- an AND, OR or XOR that changes no demanded bit (its constant's effect
  lies in bits nobody reads, or is known from the other operand's facts),
  and `zext(trunc x)` or `sext(trunc x)` back to `x`'s type whose readers
  read only the kept bits, become their operand;
- a `sext` whose readers read none of the bits above its source becomes a
  `zext` (in the pipeline, unlike R152's case: no address, compare or
  division reads it, so the loop passes see no extension of the wrong
  kind where they look);
- a constant operand of an AND, OR, XOR, ADD, SUB or MUL keeps only the bits
  that matter: of the constants that agree with it on every demanded bit
  (for a bitwise operation the other bits clear or set, for an add, sub or
  mul the low part zero- or sign-extended), one the target takes as an
  immediate (`anvil_ctx_operation_immediate`) beats one it does not, then
  the smaller magnitude wins (`(x & 0x7ffff) * 0x12345678 & 0xfffff`
  multiplies by 0x45678; ARM64 keeps `x & 7` where only bits 0, 2 and 3
  are read, since 5 is no bitmask immediate).

The redirections read a def-use snapshot and the demand solved before
them. A value a redirect hands to readers is not itself redirected (its
readers changed), nor is a reader given a new operand: that operand's
facts were solved for its own readers and may not hold at a bit the new
reader observes (in `((u & ~8) | 1 | 8) & ~8`, once `u & ~8` reads as `u`
and `| 8` as `| 1`, the last mask is needed again). The rewrites that
change bits run only when there was no redirection, and the next run of
the pass, on facts solved again, takes what remains.

Last, operations that only truncations read compute in the narrow type
(`narrow_webs`): from the operand of a truncation, the web of PHIs and of
adds, subs, muls, ANDs, ORs, XORs and shifts left by a constant below the
narrow width that it reads through such operations, less every member
something other than a member or a truncation to at most the narrow width
reads, is rebuilt in the narrow type (the low bits of these operations
read only their operands' low bits), its operands from outside truncated
(a PHI's at the end of the incoming block). It pays where the wide type
is a register pair and the narrow one is not, otherwise where it reads an
extension from outside (then read unextended) and every other operand
from outside is a constant or an extension from at most the narrow width,
but for no more operands than it narrows operations: C's `short` and `char` arithmetic
promoted to `int` and truncated back, through joins and loops
(`n <= 1 ? 1 : n * f(n - 1)` returns a 16-bit PHI of a 16-bit product),
and a `long long` sum returned as an `unsigned` computes in 32 bits on
i386 (no register pair). Within the word an operation costs the same at
either width, so a web that drops no extension stays wide: narrowed, the
`q + (q >> 63)` of a 64-bit division by a constant on ARM64 would no longer
be one shifted add.

C code that promotes a byte or a masked value to `int` and divides, reduces
or shifts it then needs no sign fix-up.

Codegen preparation reads the same facts (`operand_nonzero`,
`upper_half_zero` and `upper_half_sign` below).

### Codegen Preparation (`anvil_opt_prepare_codegen`)

`src/opt/codegen_prepare.c` runs once after the pipeline, at O1 and above,
before a backend lowers the module; its rewrites are described with the
MachineIR pipeline in doc/BACKENDS.md.  It starts with the aggregates passed
or returned by value that the target moves in registers
(`src/opt/aggregate_registers.c`, where SROA and mem2reg are enabled): the
target names their parts (`anvil_backend_ops_t.aggregate_register_parts`,
from each ABI descriptor's classification), and the function works on an
object of its own, copied part by part at the boundary: a BYVAL parameter's
at the entry (unless a branch returns to the entry block), an SRET
parameter's into the target's object before each return, a call's BYVAL
argument into a fresh object just before the call and its SRET result out
of one just after (declared parameters only, not variadic ones).  SROA,
mem2reg, constant folding, copy propagation and DCE (those enabled) then run
on the function, so the fields flow as scalars and the target's objects keep one
store and one load of each part, which MachineIR forwards (doc/BACKENDS.md,
"Aggregates by value in registers").  Then a load read only by a bitcast
between an integer and a floating type of one size loads the bitcast's type,
and a store of such a bitcast stores its operand, through the address cast
to point to it (`access_unconverted`, where the CPU has the architecture's
`exact_float_features`, as a floating access would not keep the bits
otherwise; the loads first, the stores after, a bitcast they leave unused
removed; non-volatile accesses through an address of pointer type only, so
not a global used as its own address): a struct
copied in words then moves its floating fields without a transfer between
register files, or a split into words on a 32-bit target.  A `zext` or
`sext` of `x < 0` (or `0 > x`) on a scalar integer is `x`'s sign bit
shifted down, a logical shift by the width less one for the zero extension
and an arithmetic one for the sign extension, then extended, truncated or
reinterpreted to the result's width (`shift_sign_tests`: no compare and no
flag moved into a register, on every target; after the vectorizer, which
reads such an extension as a select of the compare). A target whose shifts
take a cycle a bit prints that shift otherwise: the 68000 and 68010 (no
`ANVIL_FEATURE_M68K_BARREL_SHIFT`) through the extend bit, `add.l`,
`subx.l` and for the logical shift `neg.l`, as GCC does.  It ends with a
rewrite and marks
the backends read.  From value facts, a `sext` of a value known
non-negative where it runs becomes a `zext` (a loop counter's `(long)i`; a
zero extension is never dearer, and free after a 32-bit operation on
x86-64 or a word pair's high half on i386 and PPC32), and a `CTLZ` or
`CTTZ` whose
operand is never zero where its count is read (`operand_nonzero`): the
operand's value facts where the count runs exclude zero (a known one bit, a
guard such as the body of `while (x)` or the false arm of `if (x == 0)`, a
phi of values each nonzero on its edge, as a rotated loop's guard and latch
test give), or every reader of the count is a select taking it only when
its condition excludes zero for the operand
(`x ? ctz(x) : k`), through bitcasts; and, on a target whose word is half
the width of an integer result, whether that result's upper half is zero
(`upper_half_zero`) or its lower half's sign (`upper_half_sign`), which the
word-pair lowering reads as the operand's origin (doc/BACKENDS.md).  The backends then count without the zero case (x86 `bsf`/`bsr`
without their `cmov` or branch, a cheaper `CTTZ` where it comes from
`CTLZ`, a word-pair count as a select).  After them, a narrow signed load
whose sign nothing observes is marked (`sign_unobserved`, doc/BACKENDS.md),
so one whose extension became a `zext` loads zero-extended.  The marks are
computed here rather
than by a pass of the pipeline because a later pass could hoist or
if-convert the count past the test that proves them.  They hold for the IR
as prepared, only while one code generation lowers it: `anvil_module_codegen`
clears both marks when it is done (and before lowering at O0, which skips
the preparation), so a function changed afterwards and lowered alone through
a per-function entry point (`anvil_*_lower_func_to_mir`, the backend's
`codegen_func`) reads none.

### Block Memory Operations (code generation)

The passes see a block memory operation (doc/IR.md, "Block Memory
Operations") as a read of its source ranges and a write of its destination,
of its constant size or of unknown length: the alias facts answer through
`anvil_memory_block_range` and `anvil_memory_block_touches`
(`src/analysis/alias.c`), which load elimination, dead store elimination,
LICM's promotion, the SLP vectorizer, CSE's call invalidation
(`anvil_opt_may_change_memory`, `anvil_opt_changes_call_memory`) and call
effects read; DCE keeps every operation, and mem2reg leaves alone an alloca
an operation touches, which SROA splits ("Scalar Replacement of
Aggregates").  Three passes also draw values from them:
constant folding erases an operation of a constant size of zero (a
compare's result becomes 0; `anvil_opt_erase_empty_mem_op`, which the
lowering shares for O0); dead store elimination removes a store or a
non-volatile copy, move or fill of a constant size when a later write covers
every byte of it on every path (`anvil_memory_covers`: `anvil_memory_within`
at any offset) before anything may read them ("Dead Store Elimination");
load elimination replaces an
integer load that a fill of a constant byte and size covers, with nothing
writing the bytes between, by the byte replicated
(`anvil_opt_replicated_byte`), as one more source of the forwarding rule
(`anvil_opt_forward_plan`), so a fill also gives its value at joins.  After
the pipeline, at every level and before codegen preparation (which then
works on the loops it makes, and keeps a routine it calls),
`anvil_lower_mem_ops` (`src/opt/mem_lower.c`) rewrites each operation the
backend does not perform itself into straight code, a loop or a routine
call, as doc/IR.md describes; it allocates every block and instruction
before it changes the function, so a failure leaves the operation as it
was.

### Decimal Operations (code generation) - O1

Before the pipeline, from `ANVIL_OPT_BASIC`, `anvil_lower_decimal_ops`
(`src/opt/decimal_lower.c`) expands each decimal sum, difference, move and
comparison of packed fields of 8 bytes at most that the backend lowers as
integers (`anvil_backend_ops_t.decimal_lowering`; doc/BACKENDS.md, "Decimal
arithmetic") into the loads of its operands, integer arithmetic on their
digits and the stores of its receiver, every load before the first store
(the receiver may overlap an operand), each instruction with the call's
location. The pipeline then treats them as any other code: load
elimination forwards a receiver read again, LICM hoists an operand nothing
in the loop may write, constant folding takes a byte swap of a byte swap
back to its operand and a test of the comparison's `(a > b) - (a < b)`
against zero to one compare of the keys. The expansion is made in a block
of its own and moved in place of the call only when complete, so an
allocation failure leaves the call (`decimal_lower_regression`).

### Scalar Replacement of Aggregates (`ANVIL_PASS_SROA`) - O2

`src/opt/sroa.c`. A struct or array allocated in the entry block splits into
one scalar allocation per accessed field, which mem2reg then promotes. Every
use of its address must be a constant-index GEP or STRUCT_GEP, a pointer
BITCAST (same offset), a non-volatile scalar load or store, or a block
operation it can split (below). Any other use (an escape, an aggregate
access, a variable index) keeps the object whole.
Accesses at one offset share a slice when their types are equal, or when both
are scalars of the same size (not `i1`): integers of either signedness,
floating point and pointers alike. A copy of a struct in words then reads the
fields that its code writes, whatever their types (`double` fields copied as
`u64`, pointers as integers of their size, a union read as another member of
its size). The slice takes the first floating or pointer type among its
accesses, else the first integer one, as the integer accesses are the copies;
where the CPU lacks the architecture's `exact_float_features` (its floating
loads need not keep every bit pattern, doc/BACKENDS.md), a floating slice
that a store of another type writes (an integer or pointer of its size, or a
wider access over it) becomes the integer of its size. Such an access whose type is not its slice's goes through a value BITCAST: a
load becomes a load of the slice type plus a bitcast, a store stores the
bitcast value. The slices are the accessed ranges that contain no other one;
a wider access over several of them (a register-sized part of a small struct
copied by value, `{ int, int }` read as a `u64`) assembles them: a load
zero-extends each slice's bits into an unsigned integer of its size, shifts
them to their place in the target's byte order and ors them together (bytes
no slice holds read as zero), then converts the result to its type; a store
takes each slice's bits out of its value by shifts and truncations. A wide
store must cover its slices without a gap, and no wide access may hold an
`i1` slice. Partly overlapping accesses keep the object whole. Every
instruction and allocation precedes the rewrite.

### Promotion to SSA (`ANVIL_PASS_MEM2REG`) - O1

`src/opt/mem2reg.c`. A scalar allocated in the entry block whose every use is a
non-volatile load or store of its own type, and which is assigned on every path
before a read, becomes SSA values with pruned PHIs. After a walk that promoted
a slot of pointers, one run walks the entry block's allocations again:
promoting a slot that holds another slot's address turns the accesses through
it into direct loads and stores of that slot, so a chain of pointers to
pointers (`int **q = &p`) is promoted in one run instead of one level per
pipeline iteration, which would reach the iteration limit at nine levels. Each
repeated walk follows the removal of an allocation, so the walks are bounded.

A non-volatile block copy, move or fill of a constant size between the
object and other memory (doc/IR.md, "Block Memory Operations") splits too,
as do scalar allocations such an operation touches (into slices mem2reg
then promotes: `memcpy(&x, p, sizeof x)` becomes a load). The other
pointer cannot point into the object, whose every address use is known, so
a move is a copy. Each slice the operation's range overlaps must lie inside
it and not be an `i1`; the bytes of the range that no slice holds become
integer slices where some block operation writes them, at most the widest
scalar of the lowering (`anvil_opt_mem_scalar_bytes`: the word, 8 bytes at
most) and aligned to their size, cut at every range's and operation's
bounds so that each lies inside or outside each of them. A copy into the
object becomes, per slice in offset order, a load of the slice's type from
the source at the slice's offset in the range (`anvil_opt_offset_address`;
like the lowering's chunks, it claims the type's natural alignment, which
every target takes at any address) and a store into the slice; a copy out
of it the reverse, skipping the bytes no write reaches (they are
uninitialized, so the destination may keep its own); a fill stores its byte replicated into each slice (a constant, or a
zero extension multiplied by `0x0101...`), converted to the slice's type;
a copy onto itself (both pointers at one offset) goes. A slice a block
operation touches counts as written with bits, so where floating loads are
not exact it holds an integer. One operation becomes at most as many slices
as the lowering makes straight accesses (`ANVIL_OPT_MEM_STRAIGHT_ACCESSES`):
more values would outnumber the registers between a copy in and a copy out,
where the operations kept whole move the bytes in vectors, a loop or a call.
A compare, a volatile operation, one of a variable size, one between two
places of the object, or a larger one keeps the object whole. The
operations' rewrites come before the accesses' own, so a load one of them
reads that another rewrite replaces reaches the new instructions.

What splitting leaves in memory may be a table of constants (`int t[8] =
{...}` read at `t[v & 7]`, rebuilt by its stores at each call or each
iteration). An entry-block array or record of at most 4096 bytes (no union,
vector or `i1` inside, at most 512 scalars) becomes an internal read-only
global holding the constants, its stores and fills go, and its loads read the
global, when:

- every use of an address based on it is address arithmetic (a GEP, a
  STRUCT_GEP, a pointer BITCAST), a compare, or the address of a load, a
  store or a fill, so its address never leaves the function
  (`anvil_memory_hidden_with`, the rule dead-store elimination asks with
  PHIs, selects and every block operation allowed as well);
- no access to it is volatile, and every store writes one whole scalar at a
  constant offset with a constant:
  an integer of its size, a floating point constant, a null pointer or a
  string of its type, or an address constant (for a pointer); every fill has
  a constant byte and size and covers whole scalars (a floating or pointer
  scalar only with zeros), padding included;
- a forward dataflow over the blocks, a state per scalar (not stored on some
  path, one constant on every path, or different ones), shows each load
  reading only scalars that hold one constant there, never padding, and the
  same constant at every load. A load at a constant offset reads its bytes;
  one through a single variable index (`anvil_memory_indexed_offset`) every
  offset the index can give inside the object; any other, the whole object.
- at least one load reads it (without one there is nothing to fold). The
  dataflow sees every load, as the verifier requires every block to be
  reachable from the entry.

Every activation then holds the same contents, and as nothing outside the
function sees the address, no activation can tell its object from another's
(C asks distinct objects only where a program can compare them). The
constant-offset loads then fold (`const_fold`, the initializer of a
constant global), the others read the global in place. Scalars no load
reads take zero in the initializer. The global keeps the allocation's
alignment (one past `anvil_ctx_max_global_alignment` keeps the allocation).

### Switch Tables (`ANVIL_PASS_SWITCH_TABLE`) - O2

`src/opt/switch_table.c`. A switch of at least four cases that only chooses
values becomes a table lookup. Either every destination forwards to one merge
block whose PHIs take a constant from each, or every destination returns a
constant (a classifying function). The case values must span at most 4096
values with a density of at least 40%. The selector minus the lowest case
indexes one read-only table per chosen value. Holes, and the entry past the
range where an out-of-range index is clamped, hold the default's value, so
no branch remains. A default that is code keeps its own path:
`off u< span ? lookup : default`. Every allocation precedes the rewrite, which
then removes the forwarding blocks with their PHI entries. Other switches
lower as sorted runs and a balanced tree of compares (see
[BACKENDS.md](BACKENDS.md)).

### Tail Recursion (`ANVIL_PASS_TAIL_RECURSION`) - O2

`src/opt/tail_recursion.c`. Returns of `f(args)` or `x op f(args)` of the
function itself (`op` an integer ADD, MUL, AND, OR or XOR, associative and
commutative as they wrap; `x` computed before the call; directly or through
the PHI of a return block holding only that PHI and the return, since a jump
from the calling block skips the rest of that block; also `f(args); ret void`)
become jumps to a header after the entry whose PHIs take the parameters and an
accumulator from the operation's identity (`anvil_opt_identity`, shared with
the vectorizer's reductions: 0, 1 for MUL, all ones for AND); the other
returns combine the accumulator with their value. The steps carry no no-wrap
fact, as the reassociated order may wrap where the original did not. One
accumulator serves one operation: the first combining return names it, and a
return combining by another keeps its call
(`n & 1 ? n * f(n - 1) : n + f(n - 1)` loops through the multiply). A narrow
result computed in a wider type (`trunc(x op ext(f(args)))`, through a widened
return PHI, as C's integer promotions give) stays recursive: no pass narrows
that chain yet. A function whose entry block is a branch target is left alone,
as such a branch would bypass the header's PHIs. The rewrite makes its blocks
and instructions before changing anything, so a failed allocation leaves the
function as it was. Only a function whose frame a call in return position may
reuse is rewritten (`anvil_func_frame_reusable`: tail calls enabled, defined,
not variadic, no parameter attributes such as by-value aggregates, no alloca,
`va_start` or `stack_restore`).

### Sibling Calls (code generation) - O1

A call to another function whose result the function returns unchanged (or a
call followed by `ret void`), in a function whose frame may be reused (as for
tail recursion above), becomes a jump after the epilogue where the ABI has
sibling calls (`anvil_backend_ops_t.sibling_calls`) and the call's
convention allows it. Codegen preparation first gives a block that ends in such a call
and a branch to a block of PHIs and a return its own return
(`return_after_calls`; the merge block goes once nothing branches to it).
It moves the return only for a call passing plain arguments
(`anvil_call_args_plain`, the rule the lowering applies too); a call the
target's convention then refuses (on 64-bit PowerPC a callee outside the
module, on i386 one popping other bytes, stack arguments that do not fit)
keeps its call and gets an epilogue of its own instead of a branch to the
shared one.
The shared lowering (`anvil_ir_sibling_exit`,
`anvil_ir_sibling_args_fit`, `anvil_ir_finish_sibling_call` in
`src/backend/common/ir_lower.c`) finds the shape, each backend's call lowering
checks its convention (see [BACKENDS.md](BACKENDS.md), "Sibling Calls"). The
call must pass no by-value or result-pointer aggregate, and its stack
arguments must fit the area the function's own caller provided. O0 and Og keep
every call. `anvil_func_set_tail_calls(func, false)` keeps the function's
calls and frames: no sibling calls, no tail recursion, and the inliner does
not copy such a function into one that makes them.

### SLP Vectorization (`ANVIL_PASS_VECTORIZE`) - O3

`src/opt/vectorize.c`. In one block, as many stores of one element type as a
vector holds, to consecutive addresses of one root (a *seed*), become one
vector store when their values form a tree the target computes lane by lane.
Each width up to the preferred one is tried for a seed, and the one saving the
most per lane is taken (the narrower on a tie). A bundle (one scalar per lane) is a splat (the same value in every
lane, defined before the seed), a vector load (loads of consecutive addresses
of one root), or one operation (integer add/sub/mul/and/or/xor and
smin/smax/umin/umax, FP add/sub/mul/div, fneg and fabs, conversions between
integers and FP of one size) on every lane whose operand bundles are again
bundles; a conversion's operand bundle has the operand's lane type, so every
bundle of a tree is one vector size.
Addresses are a root plus a constant offset (`anvil_memory_offset`: GEPs with
constant indices, struct fields, bitcasts; a variable index makes the root).
The tree is computed at the seed's first store. Loads and stores moved there
must not pass an access or a block operation that may overlap them, a call
that may touch them or has an escaping effect, an atomic or a volatile access
(`anvil_memory_instr_touches`), or a stack restore. Scalars read outside the tree stay,
and a bundle built for an earlier seed of the block is reused. A vector load
is refused where the function stores narrower values into its range through
another path: the load could not take their data forwarded. The cost compares
the vector operations, loads and splats with the scalar instructions and
stores that go away.

### Call Effects (module run) - O2

`src/opt/call_effects.c`. From O2 on, `anvil_pass_manager_run_module`
optimizes callees first (`anvil_opt_call_order`, the order the inliner needs
as well) and, once a function's own optimization is over, reads its body for
the effects a call of it may have (`anvil_effect_t`, doc/API.md). What the
body cannot do goes to `effects_ruled_out`; `anvil_instr_call_effects`, the one
query every pass asks, takes the callee's contract (`anvil_func_set_effects`,
`anvil_func_set_argument_memory_only`) less those, so the callers optimized
after it see the facts. Besides the public bits, the facts say whether the
function's memory accesses are all based on its pointer arguments, as
`anvil_func_set_argument_memory_only` asserts of a declaration (the internal
bit `ANVIL_EFFECT_OTHER_MEMORY` is set when they may not be).

The body has an effect when it holds:

- read / write memory: a load / store whose address is not based on the
  function's own memory (an alloca, or its variable arguments: the call's
  copies, through `va_start`) nor, for a read, on a read-only global; a call
  that reads / writes, unless its callee touches only memory based on its
  arguments and each pointer argument points into the function's own memory
  (or, for a read, into a read-only global);
- memory not based on its pointer arguments: such an access, or such a call
  argument, not based on a pointer parameter; a call whose callee may touch
  memory other than its arguments';
- may trap: a load or store whose range is not inside a known object
  (`anvil_memory_cannot_fault`), a division by a variable, by zero or
  (signed) by -1, an operation undefined for some operands (a shift by a
  variable count: `anvil_opt_speculatable`), hexadecimal FP arithmetic
  (an exponent overflow interrupts whatever the program masks), a call that
  may trap;
- may not return: a cycle in its CFG (no loop is proven to end yet), a call
  that may not return;
- may unwind: a call that may unwind;
- observable: a volatile access, an atomic, a call that is observable, an FP
  operation that touches the floating-point environment in a function that
  reads it (it may also trap there: an unmasked exception), so its calls stay
  ordered against FP operations and other environment calls of an accessing
  caller; an unknown callee has every effect;
- capture pointers: pointer parameters, or a variable argument list.

Atomics count as reading and writing any memory and trapping. A call with
a by-value argument reads its object (the call may copy it), and may trap
unless the object is known to be there, whatever its callee does. A call through
a pointer, or to a declaration without a contract, has every effect; a
function that calls one inherits them. Floating-point operations have none
(doc/IR.md: the exception flags are not IR state).

Only definitions whose calls run this body get facts
(`anvil_opt_definition_final`: internal, or external and not preemptible;
not weak). A callee not optimized yet has none: a function calling itself,
or on a cycle of calls, keeps every effect its body reaches through them.
The facts hold only for the bodies the run optimized: the run clears them
when it ends (`anvil_opt_call_facts_clear`), on errors too, so IR changed
afterwards never meets stale facts, and a pass run alone, outside a module
run, sees only contracts.

Who uses them: DCE drops an unused call that only reads; CSE and GVN reuse
the result of an earlier equal call; LICM moves invariant calls to the
preheader and keeps cells in registers across calls that cannot touch them;
load elimination keeps values, and dead-store elimination removes stores,
across calls that cannot write or read them; the SLP vectorizer moves loads
and stores across such calls.

### CFG Simplification (`ANVIL_PASS_SIMPLIFY_CFG`)

Simplifies the control flow graph.

**Transformations:**

1. **Constant Branch Folding**: Converts conditional branches with constant conditions to unconditional branches
2. **Empty Block Removal**: Removes blocks that only contain an unconditional branch; a predecessor that already
   reaches the destination gets a second edge unless the destination's PHIs would need two values from it. A loop's
   preheader stays when the header would be left without one (`anvil_opt_preheader_needed`: it has several
   predecessors, or one with another successor), and so does a loop's dedicated exit, a block taking an exit edge from a
   block with another successor into a block with PHIs and other predecessors (`anvil_opt_exit_copies_needed`): it holds
   that edge's PHI copies after the loop, where without it the edge is critical and the lowering's block for its copies
   lands apart from the loop, a jump out and back on every exit
3. **Block Merging**: Merges a block with its single successor if the successor has only one predecessor
4. **Unreachable Code Removal**: Removes blocks not reachable from the entry block
5. **Jump Threading**: a branch on a PHI of constants (or a compare of one with a constant) sends each predecessor
   bringing a constant straight to the chosen successor; a branch on a condition computed elsewhere sends each
   predecessor whose edge implies the condition (it branches on it, or is reached through single-predecessor blocks
   from one that does) straight to its successor. Pure instructions in the join move into both successors first.
   This keeps a loop that exits on a test from carrying the test's result as a value. The join's PHIs may be read
   past it: a use the chosen successor dominates (the successor having the join as its only predecessor) reads a
   new PHI there of the join's value and the value the threaded edge brought; a use reached from the successor any
   other way keeps the edge. A loop whose latch brings the counter value that leaves it (a closed form's) loses its
   back edge this way. An edge from outside a loop that would enter it past its header (rotating the loop) is
   threaded only when no PHI needs such a repair: loop passes expect the header's test. A branch on a compare in a
   join (read only by that branch and by successor PHIs taking it from the join) is threaded as well from each
   predecessor on whose edge the operands' value facts (`anvil_opt_facts_on_edge`, a join PHI read as its value from
   that edge) decide the compare: after `if (x > 10) g(); else h();`, `if (x > 5)` is taken from g's side without
   the test, and a switch case entering the test alone decides it from the case value. This runs once the other
   threadings find nothing; one solve of the facts threads every edge it decides (threading an edge only moves the
   executions crossing it, so the other decided edges keep their outcome), at most eight solves a run, none when the
   function holds no join of that shape, and none in the cleanup SCCP runs on the CFG it folded (`anvil_opt_clean_cfg`;
   the pipeline's own run follows); a solve covers only the joins' compares and the branches into them
   (`anvil_opt_value_facts_for`). A join without PHIs needs no repair (nothing past it can read a value the edge
   skips). No threading leaves a loop two entries: an edge from outside a loop whose header is the join, sent into the
   body, is threaded only when it is the header's one entry from outside (the threaded target becomes the loop's single
   entry, `keeps_single_entry`), so later loop passes still see reducible loops.
6. **Condition chains**: a two-way branch into a block that only it enters, holding at most three speculatable
   instructions and a branch that shares one target with the first, is one branch on the AND (`br c1, S, X; S: br c2,
   T, X`) or OR (`br c1, X, S; S: br c2, X, T`) of the two conditions, a second condition on the other side inverted
   (an integer compare only that branch reads); the shared target's PHIs must take one value from both blocks. Only
   pairs strength reduction makes one compare are merged (`anvil_opt_tests_combine`: two bounds of one value, or two
   range checks one bit apart), so `c >= '0' && c <= '9'` becomes `(c - '0') u<= 9` and `isalpha`'s two ranges
   `((c & ~32) - 'A') u<= 25`; tests of different values stay branches. Chains merge before jump threading, which
   would otherwise take their edges apart. The second test's operations run on every path then, so they lose their
   no-wrap and exact flags (doc/IR.md), which held only where the first test led to them.
7. **Shared side work** (`merge_sides`): where only the block of a two-way branch enters each side, what both sides
   begin with, loads of one address, type and access (neither volatile) and pure operations of the same operands
   (`anvil_opt_same_expression`, the key CSE compares), moves before the branch, one copy kept; so do speculatable
   operations of operands defined outside the sides anywhere among the first 32 instructions of each (an instruction
   before one, a call that may not return, may keep the path from reaching it, so only what may run anyway moves:
   `n << n` after a call stays). Where the two sides are the only predecessors of one join that is not the entry block
   (which also runs first, without either), the stores to one address each ends with (but for pure operations after
   it), of one type and access, move into the join as one store, of a new PHI where the values differ; an address
   hoisted from both sides that the store alone reads moves down with it, so the access and its address share a block
   (loop strength reduction makes a stream of them). Each path runs its accesses in the same order: only the branch
   and pure operations move past them. Both sides lie in one innermost loop (`same_innermost_loop`, one CFG and loop analysis per round):
   a loop's body and its exit share no work, since the exit's copy, hoisted, would run on every pass and its value
   live across the loop. A C conditional assigning one element on both sides (`if (v > 0) b[i] = x + v; else b[i] = x -
   v;`) leaves sides that if-conversion folds into a select where the CPU selects without a branch (rule 8).
8. **If-conversion**: two-way branches over small speculatable sides (`anvil_opt_speculatable`, shared with LICM: no
   trap, memory or FP-environment effect, and no shift whose count could reach the width, which is undefined) become
   selects; FP arithmetic and conversions are not speculated, even where the FP environment is not read: each takes
   several cycles on every target and would run on both paths of a branch the IR carries no weight for, so one presumed
   predictable, and where a mask is longer than that branch the select of an arm made for it alone keeps the branch as
   well (`anvil_mir_fp_select_mask_wanted`; MCC `threshold` on x86-64: 1,304M instructions with the branch, 1,638M
   speculated); an FP compare, a negation or an absolute value still runs ahead of the branch. Sides with more than
   one instruction of work fold only where the code generator prints every select they make without a branch
   (`anvil_ctx_select_branchless`, the backends' `select_branchless`, asked with the select's condition and whether
   its arms are computed on the sides): where it prints a branch around a copy (integers on the i486, PowerPC
   without `isel`, SystemZ before z196 and m68k; an FP value by an integer condition everywhere but ARM64, and by an
   FP compare of arms computed for it with SSE alone and on PowerPC before POWER9), the select would run both sides'
   work and still branch, so the branch stays. One instruction a select by a branch runs about as cheaply as
   the branch's paths, which take a jump or an edge's copy, and the select lets later folds see one value (`x ? 32 -
   clz(x) : 0` is `32 - clz(x)`), so such sides, and a select of values computed before the branch, fold everywhere
9. **Preheaders**: when nothing else changes, every loop whose header is not the entry block and has a predecessor
   outside the loop gets a preheader
   (`anvil_opt_ensure_preheaders`, `src/opt/loop_utils.c`, which the late loop strength reduction shares): the
   canonical form the loop passes read, whatever the front end left between two loops (a loop entered straight from
   another loop's exit test, or from several blocks, has none until then). Rule 2 keeps it, so the fixpoint does
   not make and remove one in turn

The pass is aware of all source IR terminators: `br`, `br_cond`, and `switch`.
Switch defaults and case targets are included in reachability analysis,
predecessor cache reconstruction, and branch-target rewrites when an empty block
is bypassed. This keeps switch-heavy CFGs valid after simplification.

**Example:**

```
Before:
  entry:
    br_cond true, then, else
  then:
    br merge
  else:
    br merge
  merge:
    ...

After:
  entry:
    br then
  then:
    ...
```

## Branch Probabilities and Block Frequencies

`src/analysis/branch_prob.c` (`include/anvil/anvil_analysis.h`) gives every
conditional branch and switch the probability of each successor and every
block how often it runs, for code generation: the IR lowering
(`anvil_branch_profile_build`) hands each MachineIR conditional branch its
probability (`anvil_mir_set_branch_probability`) and marks the blocks
`anvil_branch_cold_blocks` names cold (`anvil_mir_set_block_cold`), and
block placement reads them there (the allocator does not yet: R184).

- **Probabilities** are numerators over `ANVIL_PROB_ONE` (2^31), integers
  throughout so the result never depends on the host's floating point. A
  terminator with branch weights (`anvil_block_set_branch_weights`) takes
  them, each successor its share (at least 1: no edge is impossible).
  Otherwise the first heuristic that applies decides, with Ball and Larus's
  ratios ("Branch Prediction for Free", PLDI 1993):
  1. a successor that is cold (`anvil_branch_cold_blocks`: marked cold,
     calling a cold or noreturn function, or every successor of which is
     cold; a least fixpoint) against one that is not: 1 to
     `ANVIL_BRANCH_HINT_WEIGHT`;
  2. staying in the innermost loop against leaving it (a back edge stays):
     124 to 4;
  3. the compare the branch tests: pointers rarely equal (a null test
     included), an integer rarely equal to a constant or negative (an order
     against 0 on either side), floating values rarely equal, 12 to 20, and
     a NaN test (an unordered or ordered compare, or a value compared with
     itself, equal unless a NaN) 1 to `ANVIL_BRANCH_HINT_WEIGHT`; a
     boolean, widened (`zext`, `sext`) or not, tested against 0 is the
     compare that made it (negated for `== 0`), not an integer that rarely
     equals a constant;
  4. otherwise even (a switch's cases alike).

  Per terminator successor (`profile.source`, aligned with
  `cfg->source_targets`), with the cold blocks (`profile.cold`).
- **Frequencies** (`anvil_graph_block_frequencies`, over `anvil_graph_t`, so
  the IR CFG, through `anvil_branch_profile_frequencies` with switch cases
  sharing a block adding up on its one CFG edge, and the MachineIR block
  graph share it): each natural loop,
  innermost first, propagates a mass of one from its header through its
  blocks in reverse postorder (an inner loop's header standing for the whole
  inner loop, which passes its exits on scaled by what enters it); the mass
  returning along back edges gives the loop's scale 1 / (1 - returning), at
  most `ANVIL_LOOP_SCALE_MAX` (4096) runs per entry. The function's region
  then does the same from the entry, and the frequencies multiply down the
  nest from `ANVIL_FREQ_ENTRY` (2^16) at the entry, saturating
  (`anvil_frequency_scale`, which also weighs placement's edges); a reachable
  block runs at least 1, an unreachable one 0. Masses are 2^24 fixed point.
  A counted loop with the static ratios runs its header 32 times per entry.
- **Cold**: a block at most 1 / `ANVIL_FREQ_COLD_RATIO` (16) as frequent as
  the entry is rarely run for placement (doc/BACKENDS.md, "Block
  placement").

The IR layout the back ends lower in (`anvil_opt_cfg_loop_layout`, given
the lowering's loop analysis and cold blocks) defers the blocks
`anvil_branch_cold_blocks` names, and those they dominate, to the end of
their loop or function. `tests/branch_layout_regression.c` checks the
weights through the API and the passes (the simplify-cfg swap and merge,
inlining a cold or noreturn callee, the switch table's range test, the IR
dump), the heuristics, the frequencies of a loop and of a nest, allocation
failure of the IR profile, the probabilities the lowering gives MachineIR
branches (a switch tree, a switch chain, a word-pair compare) and placement
on every target. MachineIR placement allocates with `malloc`, where the
context's failure injection does not reach; it returns false and leaves the
function as it was when memory runs out.

## API Reference

### Pass Manager

```c
/* Create/destroy pass manager */
anvil_pass_manager_t *anvil_pass_manager_create(anvil_ctx_t *ctx);
void anvil_pass_manager_destroy(anvil_pass_manager_t *pm);

/* Set optimization level (enables/disables passes accordingly) */
anvil_error_t anvil_pass_manager_set_level(anvil_pass_manager_t *pm,
                                            anvil_opt_level_t level);
anvil_opt_level_t anvil_pass_manager_get_level(anvil_pass_manager_t *pm);

/* Enable/disable individual passes */
anvil_error_t anvil_pass_manager_enable(anvil_pass_manager_t *pm,
                                         anvil_pass_id_t pass);
anvil_error_t anvil_pass_manager_disable(anvil_pass_manager_t *pm,
                                          anvil_pass_id_t pass);
bool anvil_pass_manager_is_enabled(anvil_pass_manager_t *pm, anvil_pass_id_t pass);

/* A built-in pass's table entry (NULL: no such pass); the pass of a name (ANVIL_PASS_CUSTOM: none) */
const anvil_pass_info_t *anvil_pass_get_info(anvil_pass_id_t pass);
anvil_pass_id_t anvil_pass_find(const char *name);

/* Run passes: unchanged, changed, or error (also stored on the context) */
anvil_pass_result_t anvil_pass_manager_run_func(anvil_pass_manager_t *pm,
                                                 anvil_func_t *func);
anvil_pass_result_t anvil_pass_manager_run_module(anvil_pass_manager_t *pm,
                                                   anvil_module_t *mod);

/* Register custom pass */
anvil_error_t anvil_pass_manager_register(anvil_pass_manager_t *pm, 
                                           const anvil_pass_info_t *pass);
```

### Context Integration

```c
/* Set/get optimization level for context */
anvil_error_t anvil_ctx_set_opt_level(anvil_ctx_t *ctx, anvil_opt_level_t level);
anvil_opt_level_t anvil_ctx_get_opt_level(anvil_ctx_t *ctx);

/* Get pass manager for context (creates if needed) */
anvil_pass_manager_t *anvil_ctx_get_pass_manager(anvil_ctx_t *ctx);

/* Optimize module before codegen */
anvil_error_t anvil_module_optimize(anvil_module_t *mod);
```

### Built-in Pass Functions

```c
/* Can be called directly for custom pipelines */
anvil_pass_result_t anvil_pass_const_fold(anvil_func_t *func);
anvil_pass_result_t anvil_pass_dce(anvil_func_t *func);
anvil_pass_result_t anvil_pass_simplify_cfg(anvil_func_t *func);
anvil_pass_result_t anvil_pass_strength_reduce(anvil_func_t *func);
anvil_pass_result_t anvil_pass_copy_prop(anvil_func_t *func);
anvil_pass_result_t anvil_pass_dead_store(anvil_func_t *func);
anvil_pass_result_t anvil_pass_load_elim(anvil_func_t *func);
anvil_pass_result_t anvil_pass_cse(anvil_func_t *func);
anvil_pass_result_t anvil_pass_store_load_prop(anvil_func_t *func);
```

### Pass Information Structure

```c
typedef struct {
    anvil_pass_id_t id;
    const char *name;
    const char *description;
    anvil_pass_func_t run;
    anvil_opt_level_t min_level;
} anvil_pass_info_t;

typedef anvil_pass_result_t (*anvil_pass_func_t)(anvil_func_t *func);
```

## Usage Examples

### Basic Usage

```c
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

int main(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S390, NULL);
    
    /* Enable O2 optimization */
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    
    anvil_module_t *mod = anvil_module_create(ctx, "test");
    
    /* ... build IR ... */
    
    /* Optimize before codegen */
    anvil_module_optimize(mod);
    
    /* Generate code */
    char *output = NULL;
    size_t len = 0;
    anvil_module_codegen(mod, &output, &len);
    
    printf("%s", output);
    
    free(output);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    
    return 0;
}
```

### Fine-Grained Control

```c
/* Get pass manager */
anvil_pass_manager_t *pm = anvil_ctx_get_pass_manager(ctx);

/* Enable specific passes */
anvil_pass_manager_enable(pm, ANVIL_PASS_CONST_FOLD);
anvil_pass_manager_enable(pm, ANVIL_PASS_STRENGTH_REDUCE);

/* Disable specific passes */
anvil_pass_manager_disable(pm, ANVIL_PASS_DCE);

/* Run on module */
anvil_pass_manager_run_module(pm, mod);
```

### Custom Pass

```c
/* Define custom pass function */
anvil_pass_result_t my_peephole_pass(anvil_func_t *func)
{
    bool changed = false;
    
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            /* ... custom optimization logic ... */
        }
    }
    
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* Register with pass manager */
anvil_pass_info_t my_pass = {
    .id = ANVIL_PASS_CUSTOM,
    .name = "peephole",
    .description = "Custom peephole optimizations",
    .run = my_peephole_pass,
    .min_level = ANVIL_OPT_STANDARD
};

anvil_pass_manager_t *pm = anvil_ctx_get_pass_manager(ctx);
anvil_pass_manager_register(pm, &my_pass);
```

A custom pass changes only the function it receives. A module run records
facts about the functions it has optimized (call effects, above) that a
change to another function would make stale; a function the pass adds to
the module is not optimized by the run that is under way.

## Generated Code Examples

### Constant Folding (S/390)

**Before optimization:**
```hlasm
TEST_CONST_FOLD$ENTRY DS    0H
         LA    R2,3            Load constant 3
         LHI   R0,5            Add 5, logically (doc/MAINFRAME.md, "The program mask")
         ALR   R2,R0
         LR    R15,R2          Result in R15
```

**After optimization:**
```hlasm
TEST_CONST_FOLD$ENTRY DS    0H
         LA    R15,8           Load constant 8 directly
```

### Strength Reduction (S/390)

**Before optimization:**
```hlasm
TEST_STRENGTH$ENTRY DS    0H
         L     R2,0(,R11)      Load param
         L     R2,0(,R2)
         LA    R3,8            Load constant 8
         MSR   R2,R3           Multiply (expensive)
         LR    R15,R2
```

**After optimization:**
```hlasm
TEST_STRENGTH$ENTRY DS    0H
         L     R2,0(,R11)      Load param
         L     R2,0(,R2)
         LA    R3,3            Load shift amount
         SLL   R2,0(R3)        Shift left by 3 (x * 8 = x << 3)
         LR    R15,R2
```

## Implementation Details

### Pass Execution Order

The pass manager runs enabled built-in passes in an explicit order (defined by
`pass_exec_order[]` in `src/opt/opt.c`), independent of the enum/registration
order. Opportunity-creating passes run first and DCE sweeps up at the end of each
fixpoint iteration:

1. SROA, mem2reg, SCCP, known bits and value ranges
2. Copy propagation, constant folding, CSE, GVN, strength reduction
3. Store-load propagation (Og and O1), dead stores, redundant loads
4. CFG simplification, switch tables, tail recursion
5. LICM (with scalar promotion), loop idioms, closed forms, complete unrolling, loop tables
6. Loop vectorization, loop strength reduction, runtime unrolling
7. Inlining, SLP vectorization
8. Dead code elimination
9. Custom passes (in registration order)

Only passes that are enabled for the current optimization level (or enabled
individually) actually run; the order above is the sequence within each fixpoint
iteration.

### Fixpoint Iteration

The pass manager verifies the function before its first pass, then right
after every custom pass and every built-in pass that reports a change: a
built-in pass that reports none left the IR it was given, already verified,
and code generation verifies the module again after optimization. It iterates
until no pass reports changes. The fixpoint bound defaults to 10 and can be changed with
`anvil_pass_manager_set_iteration_limit()`. If the pipeline still changes IR at
the configured bound, execution returns `ANVIL_PASS_RUN_ERROR`; reaching the
bound is never reported as successful.
The inliner spends a growth budget the run keeps, so cleanup that shrinks the
function does not resume it: it adds at most `INLINE_CALLER_GROWTH`
instructions (1024, `src/opt/inline.c`) to a caller in one run of
`anvil_pass_manager_run_func` (the function's `inline_budget`, an
`anvil_inline_budget_t` reset when the run ends), or in one run of
`anvil_pass_inline` alone. A caller of a few hundred small calls therefore
keeps the later ones as calls instead of taking more rounds than the bound.
Custom passes run only when the current level reaches their `min_level`.
Manually enabled built-in passes still run at O0.

A pass that rewrites loops takes every loop in one run, so a function with
more loops than the bound still converges. Closed forms, runtime unrolling
and the loop vectorizer rewrite one loop at a time through
`anvil_opt_rewrite_loops` (`src/opt/loop_utils.c`), which rebuilds the CFG
and the loop analysis (and def-use chains where asked) after each rewrite
and offers the loops again until none is rewritten; a rewrite leaves its
loop in a form taken at most a bounded number of times more (an unrolled or
vectorized header is marked; an indexed search is vectorized next).
`anvil_opt_ensure_preheaders` runs the same way. Loop strength reduction and
loop tables, which add no blocks, visit every loop over one analysis
(`anvil_opt_each_loop`).

### Source Locations

Passes keep the source locations of doc/IR.md ("Source locations") through
the shared helpers, not a rule of their own:

- `anvil_instr_copy_attributes` copies the location with the other
  attributes, so a copy (unrolling, runtime unrolling, inlining, loop
  versions, LICM's promoted store) keeps its original's.
- `anvil_opt_insert_before(position, instr)` gives an instruction without a
  location (a PHI excepted) the location of `position`. Placed before the
  instruction it replaces or expands (strength reduction, SROA's scalar
  slots), it takes that one's line; placed before a terminator (code a loop
  pass puts in a preheader or a latch), the terminator's; placed at the head
  of the entry block (LICM's promoted slots), the first instruction's; moved
  there with no location of its own (a hoisted side block), the position's.
  Codegen preparation's address copies, sunk next to the accesses that fold
  them, take the access's line, and the SLP vectorizer's vector operations
  the line of the store group they feed.
- The loop vectorizer's vector operations take the location of the scalar
  instruction they widen (`lv_plan.origin`, mixed widths included; a
  broadcast the line of the operation it feeds), the reductions' tails
  after the loop their PHI's, the vector loop's step, trip test and early
  exits the scalar loop's, and the guard, the identities and branch of
  `vec.setup` and `vec.join`'s branch the preheader branch they replace; an
  open search's setup, steps, tests and resumption likewise take the
  preheader's branch and the scalar loop's. The inliner's branch into the body takes the call's, a
  preheader's branch the first outside predecessor's branch it takes over
  (`anvil_opt_create_preheader`), the return codegen preparation copies into a block ending in a call the
  original return's, and LICM's store marks the store's.
- The integer expansion of decimal operations (`anvil_lower_decimal_ops`)
  gives every instruction it makes the call's location.
- The lowering of block memory operations (`anvil_lower_mem_ops`) gives
  every instruction it makes, the PHIs excepted, the operation's location:
  the straight code, the loops, the compares, a move's direction test, the
  branch into the expansion and the routine call (`mem_ops_regression`
  checks the instructions and the x86-64 line table).
- A moved instruction with a location keeps it; a merged one keeps the
  location of the instruction that stays.

Each pass the pass manager runs starts with the builder's current location
cleared and gives it back afterwards, and `anvil_module_codegen` does the same
for code generation: an instruction a pass or a custom pass builds through
the builder API takes no stale location (a custom pass may set its own, which
ends with it). The built-in passes create their instructions directly, never
through the builder, so they take no builder location when a front end calls
one on its own either. `debug_loc_regression` builds a program over two files
and checks, on every target and at O0 to O3, that every location left names
one of the program's lines, that the return keeps its line, that the
multiply or the shift replacing it keeps its line, that the inliner's branch
takes the call's line and that the inlined body keeps the callee's lines;
that code generation and a pass called on its own leave no builder location
behind; that code generation gives the same text with and without
locations; and with allocations failing at every point of an O3 run, that
the IR still verifies and its locations still name the module's files.

### Thread Safety

The pass manager is **not** thread-safe. Each thread should have its own context and pass manager.

## Source Files

| File | Description |
|------|-------------|
| `include/anvil/anvil_opt.h` | Public API header |
| `src/opt/opt.c` | Pass manager implementation |
| `src/opt/const_fold.c` | Constant folding pass |
| `src/opt/dce.c` | Dead code elimination pass |
| `src/opt/simplify_cfg.c` | CFG simplification pass, including `switch` reachability/target rewrites |
| `src/analysis/branch_prob.c` | Branch probabilities and block frequencies |
| `src/opt/strength_reduce.c` | Strength reduction |
| `src/opt/copy_prop.c` | Copy propagation |
| `src/opt/store_load_prop.c` | Store-load propagation |
| `src/opt/dead_store.c` | Dead store elimination |
| `src/opt/load_elim.c` | Redundant load elimination |
| `src/opt/ctx_opt.c` | Context integration |
| `src/opt/cse.c` | Common subexpression elimination |
| `src/opt/cse_table.h` | CSE's expression table (tested directly by `cse_table_regression`) |
| `src/opt/call_order.c` | Callee-first order of a module, cycles of calls |
| `src/opt/call_effects.c` | Call effects of defined functions |
| `src/opt/closed_form.c` | Closed forms of counting loops |
| `src/opt/loop_idiom.c` | Loops filling or copying memory become block operations |
| `src/opt/loop_utils.c` | Loop shapes shared by the loop passes: preheaders, counted loops and their trip counts |
| `src/opt/value_facts.c` | Known bits and value ranges of integer values, with facts from dominating branches |
| `src/opt/known_bits.c` | The known-bits pass: rewrites the value facts and the demanded bits allow |
| `src/opt/demanded_bits.c` | Demanded bits: the bits of each integer value its readers observe |
| `src/opt/sroa.c` | Scalar replacement of aggregates |
| `src/opt/codegen_prepare.c` | Codegen preparation and the marks the backends read |
| `src/opt/decimal_lower.c` | Code generation: small packed decimal operations as integer arithmetic |
| `src/opt/aggregate_registers.c` | Codegen preparation: by-value aggregates copied part by part where the target moves them in registers |
