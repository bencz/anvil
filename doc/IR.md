# ANVIL Intermediate Representation Specification

This document specifies the ANVIL IR (Intermediate Representation).

## Table of Contents

1. [Overview](#overview)
2. [SSA Form](#ssa-form)
3. [Module Structure](#module-structure)
4. [Types](#types)
5. [Values](#values)
6. [Instructions](#instructions)
7. [Floating-Point Instructions](#floating-point-instructions)
8. [Decimal Arithmetic](#decimal-arithmetic)
9. [Well-Formedness Rules](#well-formedness-rules)
10. [Source Locations](#source-locations)
11. [Example IR](#example-ir)
12. [IR Debug/Dump API](#ir-debugdump-api)
13. [Lowering to Assembly](#lowering-to-assembly)

## Overview

ANVIL IR is a low-level, typed, SSA-based intermediate representation designed for code generation. It is similar in spirit to LLVM IR but simpler and more focused on practical code generation for multiple architectures.

**Key Characteristics:**
- **SSA Form**: Static Single Assignment for clean dataflow
- **Typed**: All values have explicit types
- **Low-level**: Close to machine operations
- **Portable**: Architecture-independent representation
- **Extensible**: Easy to add new operations and types

## SSA Form

ANVIL IR uses Static Single Assignment (SSA) form:

1. Every value is assigned exactly once
2. Every use of a value refers to exactly one definition
3. PHI nodes are used to merge values from different control flow paths

**Benefits:**
- Simplifies dataflow analysis
- Enables many optimizations
- Makes register allocation easier

## Module Structure

```
Module
├── Name
├── Functions[]
│   ├── Name
│   ├── Type (return type, parameter types)
│   ├── Linkage
│   └── Blocks[]
│       ├── Name (label)
│       └── Instructions[]
│           ├── Operation
│           ├── Operands[]
│           └── Result (optional)
└── Globals[]
    ├── Name
    ├── Type
    └── Initializer (optional)
```

## Types

### Primitive Types

| Type | Description | Size (bytes) |
|------|-------------|--------------|
| void | No value | 0 |
| i1 | First-class one-bit boolean (byte-addressable storage) | 1 |
| i8 | 8-bit signed integer | 1 |
| i16 | 16-bit signed integer | 2 |
| i32 | 32-bit signed integer | 4 |
| i64 | 64-bit signed integer | 8 |
| u8 | 8-bit unsigned integer | 1 |
| u16 | 16-bit unsigned integer | 2 |
| u32 | 32-bit unsigned integer | 4 |
| u64 | 64-bit unsigned integer | 8 |
| f32 | 32-bit IEEE float | 4 |
| f64 | 64-bit IEEE double | 8 |

**Boolean contract:** `i1` has semantic bit width 1, size 1 and alignment 1 so
it can be loaded and stored on byte-addressable targets. Comparisons produce
`i1`; `br_cond` and `select` require exactly `i1` (never `i8`/`u8`). Boolean
`and`, `or`, `xor`, `not`, equality, PHI, select, load/store and integer
extension/truncation are supported. Arithmetic, division, shifts, negation and
relational comparison on `i1` are invalid.

### Decimal Types

```
decimal.packed(precision, scale)
decimal.zoned(precision, scale)
decimal.zoned_ascii(precision, scale)
decimal.packed.unsigned(precision, scale)
```

Fixed-point decimal types (business data: COBOL's, PL/I's, RPG's), created
with `anvil_type_decimal()`, `anvil_type_decimal_packed()`,
`anvil_type_decimal_zoned()` (signed) or `anvil_type_decimal_unsigned()`. The
value is the digits divided by 10^scale. The bytes are the same on every
target:

- **Packed** (`ANVIL_DECIMAL_PACKED`): two digits a byte, the most significant
  first, then a sign nibble: C plus, D minus, F for an unsigned decimal
  (reading takes B as minus and A and E as plus too). The size is
  `(precision + 2) / 2` bytes; an even precision leaves the first nibble a
  zero pad.
- **Zoned** (`ANVIL_DECIMAL_ZONED`): a digit a byte in IBM's zones, `F0` to
  `F9`, the last byte's zone the sign (C plus, D minus; F unsigned).
- **ASCII zoned** (`ANVIL_DECIMAL_ZONED_ASCII`): a digit a byte as ASCII's
  digits (`30` to `39`), the last byte's zone 7 for minus (`70` to `79`).

`scale` must not exceed `precision`. Decimal constants are created with
`anvil_const_decimal()` from a literal (`"-123.45"`: a sign, digits and a
point) and are emitted as those bytes on every target (HLASM `DC X`, GNU
`.byte`); an unsigned decimal has no negative constant, and a zero is
stored positive. Two decimal types are equal only when encoding, precision,
scale and signedness all match.

### Derived Types

#### Pointer Type

```
ptr<T>
```

A pointer to type T. Size depends on target architecture.

#### Array Type

```
[N x T]
```

An array of N elements of type T.

#### Struct Type

```
{ T1, T2, ..., Tn }
<{ T1, T2, ..., Tn }>       // packed literal
%Node = type opaque          // identified declaration
%Node = type { i32, ptr<%Node> }
```

A literal structure compares structurally. An identified `%Name` type compares
nominally and can be declared opaque, allowing self- and mutually-recursive
graphs through pointers. Its body is defined once. Field offsets and tail
padding come from the context's frozen target `DataLayout`; a context has no
implicit/default target, so one must be selected before any IR or composite
type is created. Packed bodies use
byte alignment and no inter-field padding. A non-packed body may give a
member a stricter alignment than its natural one (a power of two,
`anvil_type_struct_set_body_aligned`); its offset, the record's alignment
and size follow it.

#### Function Type

```
T(T1, T2, ..., Tn)
T(T1, T2, ..., Tn, ...)  // variadic
```

A function returning T with parameters T1 through Tn.

## Values

### Constants

```
const_i32 42           // Integer constant
const_f64 3.14159      // Float constant
const_null ptr<i32>    // Null pointer
const_string "hello"   // String constant
const_array [i16 x 3] { 1, 2, 3 }  // Array constant
```

A floating constant (`f32`, `f64`) holds a value of the target's floating-point format of its width,
which code generation encodes as that format's image (`anvil_fp_format_bits`: IEEE 754, or HFP with
its largest magnitude for a value it cannot hold). `anvil_const_f32` takes a binary32 value, which an
HFP target rounds once more; `anvil_const_float_rounded` rounds a double once to the target's format
(`anvil_ctx_round_float`), so an HFP short constant is the nearest HFP short value to the source's and
has HFP short's whole range (doc/API.md, "Constants API"). Constant folding of floating operations
runs only where the format is IEEE 754 (the host's arithmetic is not HFP's).

### Parameters

Function parameters are referenced by index:

```
param 0    // First parameter
param 1    // Second parameter
```

### Instruction Results

Most instructions produce a result value that can be used by other instructions:

```
%result = add %a, %b
%x = load %ptr
```

### Global Variables

Global variables are referenced by name:

```
@global_var
```

## Instructions

Each operation has a fixed operand count, a minimum (`call`, `gep`, `phi`, `switch`) or none or one (`alloca`, `ret`),
and either always defines a value or never does (a `call` defines one when its callee returns one). The verifier checks
those, and that every operand is a value of the function's module (a constant, a global or function of the module, a
parameter of the function, or a result of one of its instructions), before the operation's own type rules.

### Arithmetic Instructions

#### Normative scalar semantics

- Integer `add`, `sub`, `mul` and integer `neg` wrap modulo `2^N`, where `N`
  is the semantic bit width. Signed overflow is therefore not a separate IR
  event for these opcodes.
- An integer `add`, `sub`, `mul`, `neg` or `abs` may carry the **no-wrap** flag
  (`anvil_set_no_wrap`, dumped as `nowrap`): the frontend guarantees that
  the exact mathematical result (per lane, for vectors) lies in the range
  of the result type under its signedness: no signed overflow for a
  signed type, no unsigned carry or borrow for an unsigned one. When the
  guarantee fails the operation does not trap, but its result is
  undefined, and so is every computation that depends on it; the
  operation itself stays safe to execute speculatively. The optimizer may
  therefore treat a flagged operation as exact arithmetic: the extension
  of a flagged sum is the sum of the extensions, and a counter stepped by
  a flagged increment widens to a register-width one. Passes that rewrite
  or merge flagged operations drop the flag unless it still holds, and so
  do those that move one where the guarantee was not given (a condition
  chain's second test computed on every path); a select depends only on
  the arm it takes, so if-conversion keeps the flags of its arms.
- On an integer `trunc` the same flag means **exact**: the source equals
  the result extended by the result type's signedness (sign for a signed
  type, zero for an unsigned one), so no bits are lost. Otherwise the
  result is undefined, as above. Extensions of exact truncations back to
  the wide type fold to the wide values, and so do compares of them where
  the compare holds for the wide type and the truncation then dies
  (doc/OPTIMIZATION.md).
- On an integer `sdiv` or `udiv` the flag also means **exact**: the
  dividend is a multiple of the divisor (a pointer difference divided by
  the element size). Otherwise the result is undefined. An exact division
  by a constant `2^k * o` (`o` odd) is a shift right by `k` and a multiply
  by `o`'s inverse modulo `2^width`.
- `sdiv`/`smod` require signed integer types; `udiv`/`umod` require unsigned
  integer types. Division by zero and signed `MIN / -1` (and its corresponding
  remainder) are immediate undefined behavior in ANVIL IR. There is no
  implicit target trap and no poison value. The verifier checks types, not
  runtime operand values.
- Shift operands must be non-`i1` integers. A negative shift amount or an
  amount greater than or equal to the value bit width is immediate undefined
  behavior. Frontends needing language exceptions must emit explicit checks
  and control flow before division or shifts; they must not rely on an ISA's
  incidental trap behavior.
- Signed relational predicates require signed integer operands and unsigned
  predicates require unsigned operands. Pointer values support only `cmp_eq`
  and `cmp_ne`; ordering a pointer is not valid IR.

Pointer values retain the provenance of their allocation/global through GEP
and pointer-preserving casts, and a PHI or select of pointers into one object
points into it. `ptrtoint` exposes the target-width address bits;
`inttoptr(ptrtoint(p))` may recover `p` when no bits were lost. Dereferencing a
pointer synthesized from unrelated integer bits, or comparing provenance by
integer ordering, has undefined behavior. Frontends that need a managed
object/reference model should keep references as pointers and use explicit
runtime metadata rather than integer arithmetic.

#### add

```
%result = add %lhs, %rhs
```

Integer addition (floating point uses `fadd`).

**Operands:**
- `%lhs`: Left operand (integer)
- `%rhs`: Right operand (same type as lhs)

**Result:** Same type as operands

#### sub

```
%result = sub %lhs, %rhs
```

Integer or floating-point subtraction.

#### mul

```
%result = mul %lhs, %rhs
```

Integer or floating-point multiplication.

#### umulh / smulh

```
%result = umulh %lhs, %rhs
%result = smulh %lhs, %rhs
```

The high half of the double-width product of two integers of one type,
unsigned or signed (`anvil_build_umulh`, `anvil_build_smulh`). Legal only
where the backend prices it (`anvil_vector_shape_cost`,
`ANVIL_VECTOR_SHAPE_SCALAR`); strength reduction divides by constants with
it.

#### sdiv

```
%result = sdiv %lhs, %rhs
```

Signed integer division.

#### udiv

```
%result = udiv %lhs, %rhs
```

Unsigned integer division.

#### smod

```
%result = smod %lhs, %rhs
```

Signed integer modulo (remainder).

#### umod

```
%result = umod %lhs, %rhs
```

Unsigned integer modulo.

Division and modulo are always explicit about signedness: frontends use
`sdiv`/`udiv` and `smod`/`umod`.

#### neg

```
%result = neg %val
```

Integer negation. Floating-point negation uses the distinct `fneg` opcode.

### Bitwise Instructions

#### and

```
%result = and %lhs, %rhs
```

Bitwise AND.

#### or

```
%result = or %lhs, %rhs
```

Bitwise OR.

#### xor

```
%result = xor %lhs, %rhs
```

Bitwise XOR.

#### not

```
%result = not %val
```

Bitwise NOT (one's complement).

#### shl

```
%result = shl %val, %amount
```

Shift left. Shifts `%val` left by `%amount` bits.

#### shr

```
%result = shr %val, %amount
```

Logical shift right. Shifts `%val` right by `%amount` bits, filling with zeros.

#### sar

```
%result = sar %val, %amount
```

Arithmetic shift right. Shifts `%val` right by `%amount` bits, preserving sign.

### Comparison Instructions

All comparison instructions return `i1`. Operands must have the same type.
Signed relational predicates require signed integers; unsigned relational
predicates require unsigned integers. Pointers support equality/inequality
only. Floating-point comparison uses `fcmp` and an explicit predicate.

#### cmp_eq

```
%result = cmp_eq %lhs, %rhs
```

Equal comparison.

#### cmp_ne

```
%result = cmp_ne %lhs, %rhs
```

Not equal comparison.

#### cmp_lt

```
%result = cmp_lt %lhs, %rhs
```

Signed less than.

#### cmp_le

```
%result = cmp_le %lhs, %rhs
```

Signed less than or equal.

#### cmp_gt

```
%result = cmp_gt %lhs, %rhs
```

Signed greater than.

#### cmp_ge

```
%result = cmp_ge %lhs, %rhs
```

Signed greater than or equal.

#### cmp_ult

```
%result = cmp_ult %lhs, %rhs
```

Unsigned less than.

#### cmp_ule

```
%result = cmp_ule %lhs, %rhs
```

Unsigned less than or equal.

#### cmp_ugt

```
%result = cmp_ugt %lhs, %rhs
```

Unsigned greater than.

#### cmp_uge

```
%result = cmp_uge %lhs, %rhs
```

Unsigned greater than or equal.

### Memory Instructions

#### alloca

```
%ptr = alloca T
```

Allocates space for one value of type T on the stack. Returns a pointer to the allocated space.

**Result:** `ptr<T>`

A **dynamic-size** form (`anvil_build_alloca_dyn`) is also available: it takes an
integer `count` operand and reserves space for `count` elements of type T. The
verifier requires the single extra operand to be an integer.  Both forms take
an alignment beyond the type's (`anvil_build_alloca_aligned`,
`anvil_build_alloca_dyn_aligned`), up to `anvil_ctx_max_stack_alignment`: a
fixed one aligns its frame slot (the prologue realigns the frame where the
callers keep less), a dynamic one rounds its address up within an area
enlarged by the distance.
Mainframe lowering computes `count * sizeof(T)`, aligns the reservation, updates
the stack/backchain according to the selected variant, and keeps fixed frame and
outgoing-call areas disjoint from the dynamic allocation.

#### stack_save / stack_restore

```
%sp = stack_save
stack_restore %sp
```

`stack_save` (`anvil_build_stack_save`) returns the current extent of the
dynamic stack as an opaque `i8*`; `stack_restore`
(`anvil_build_stack_restore`) gives back every dynamic allocation made after
the `stack_save` that defined its operand. A front end brackets the scope of
a variable-length object with them, so a loop that allocates one each
iteration does not grow the stack. The operand must be a value a
`stack_save` of the same function returned (possibly through a `phi` or a
`select`), and serves only to restore; a pointer into a released allocation
is dangling. The builder and the verifier check only that the result and
the operand are `i8*`.

`stack_save` has no side effect: dead-code elimination removes an unused
one, but CSE never merges two (the extent changes between them).
`stack_restore` is a memory operation that is never removed; it counts as a
memory change (`anvil_opt_may_change_memory`), so the passes that ask it
(CSE forgets the calls it has seen that read memory; vector packing groups
no access across it) treat it as a write. Load elimination and LICM's
promotion, which follow stores to the same address, may forward a value
across it: only an access to the released storage could tell, and that
storage is dead after the restore. MIR carries them as
`ANVIL_MIR_OP_STACK_SAVE` (a GPR definition) and
`ANVIL_MIR_OP_STACK_RESTORE` (a GPR use). The restore moves the stack
pointer like `DYN_ALLOCA` (`anvil_mir_op_moves_stack_pointer`): instruction
selection keeps it in order with stack-pointer-relative accesses, and a
function with one keeps a frame record (`anvil_mir_moves_stack_pointer`).
The save only reads it.
Lowering:

| Target | stack_save | stack_restore |
|---|---|---|
| x86-64, i386 | `mov %rsp/%esp, reg` | `mov reg, %rsp/%esp` |
| ARM64 | `mov xN, sp` | `mov sp, xN` |
| PowerPC 32/64/64LE | `mr rN, %r1` | `mr %r1, rN` (the word at 0(r1) is still the one stored there before the save) |
| SystemZ MVS (S/370 to z/Arch) | `LR`/`LGR reg,R13` | `LR`/`LGR R13,reg`, then the forward chain of the frame (`ST R13,8(,R11)` or `STG R13,16(,R11)`) |
| SystemZ Linux (s390x) | `LGR reg,R15` | `LGR R15,reg` |

Restoring to a saved extent re-establishes the outgoing argument area as it
was at the save: every target places it below the dynamic allocations.

#### load

```
%val = load %ptr
```

Loads a value from memory.

**Operands:**
- `%ptr`: Pointer to load from

**Result:** Type pointed to by `%ptr`

#### store

```
store %val, %ptr
```

Stores a value to memory.

**Operands:**
- `%val`: Value to store
- `%ptr`: Pointer to store to

**Result:** None

A load or store may carry an alignment (`align(N)`), `volatile` and an alias
class (`class(name)`, `anvil_alias_class_create`): a load never reads bytes
last written by a store of a disjoint class (two classes of one tree,
neither containing the other), so passes may move a load, or forward a
value, across such a store; two stores, or a load and a later store, keep
their order whatever their classes. Without a class an access may touch any
memory.

#### gep (Get Element Pointer)

```
%ptr = gep %base, %idx1, %idx2, ...
```

Computes the address of a sub-element of an aggregate type.

**Operands:**
- `%base`: Base pointer
- `%idx1, %idx2, ...`: Indices

**Result:** Pointer to the element

**Example:**
```
// struct Point { int x, y; };
// Point *p;
// &p->y is:
%y_ptr = gep %p, 0, 1    // First 0 dereferences p, 1 selects field y
```

### Block Memory Operations

```
mem_copy %dst, %src, %size        // anvil_build_mem_copy
mem_move %dst, %src, %size        // anvil_build_mem_move
mem_fill %dst, %value, %size      // anvil_build_mem_fill
%order = mem_compare %a, %b, %size  // anvil_build_mem_compare
```

Operations on `%size` bytes of memory, `%size` an integer (not `i1`) that
may be a constant or a value known only when the code runs; a zero size
touches nothing.  Each pointer operand is a pointer of any pointee type or a
data global (the global itself, as for a load or a store).

- `mem_copy` copies the bytes at `%src` to `%dst`; the ranges are the same
  (a copy of an object onto itself) or do not overlap.  A routine registered
  for it must take equal ranges too.
- `mem_move` does the same for ranges that may overlap: `%dst` receives the
  bytes `%src` held before the operation.
- `mem_fill` stores `%value`, an `i8` or `u8` (not a global), in every byte.
- `mem_compare` orders the ranges by their first differing byte, read
  unsigned: its `i32` result is negative when `%a`'s byte is the smaller,
  positive when it is the larger, zero when the ranges are equal.  Only the
  sign is defined.

**Attributes** (`anvil_mem_op_attrs_t`, NULL for none): `dst_align` is what
the first pointer is known to be a multiple of and `src_align` the second's
(a power of two; 0 or 1 when nothing is known; a fill has no `src_align`).
The dump prints them as `align(N)` and `src_align(N)`.  `is_volatile` makes
every byte of the destination written exactly once and every byte read at
most once (a compare stops at the first difference), by accesses that never
overlap, always inline (never by a routine, which promises no access
pattern), and keeps the operation from being removed, merged or forwarded.

The optimizer treats an operation as a read (copy and move: the source;
compare: both ranges) and a write (copy, move and fill: the destination) of
its ranges, of an unknown length when the size is not constant
(`anvil_memory_block_range`, `anvil_memory_block_touches`).

**Lowering.**  Code generation (`anvil_lower_mem_ops`, `src/opt/mem_lower.c`)
runs at every optimization level after the optimizer and before codegen
preparation (doc/OPTIMIZATION.md), so the preparation works on its loops and
a routine it calls is no dead function.  A function lowered alone through a
per-function entry point (`anvil_*_lower_func_to_mir`, a backend's
`codegen_func`) must hold no block memory operation.  For each operation it
asks the backend (`anvil_backend_ops_t.mem_lowering`, default
`anvil_mem_default_lowering`) for one of three strategies, given the
operation, its size when constant, the alignments, volatility, whether a
compare's readers only test it against zero, and how many accesses the
straight expansion takes (0 when it takes more than 8):

- **expand**: straight loads and stores for a constant size, in the widest
  unit the target loads and stores (16-byte vectors when the cost hooks
  accept `<16 x i8>` loads and stores, and for a fill a splat; otherwise the
  widest scalar up to 8 bytes), then narrower powers of two; unless the
  operation is volatile the last chunk ends at the end and overlaps the one
  before.  A copy pairs its loads before its stores, a move loads every chunk
  before storing any.  A compare whose readers only test it against zero ORs
  the XORs of its chunks; a three-way compare tests chunk by chunk, read as
  big-endian numbers (byte-reversed on a little-endian target), and orders
  the first that differs.  A size known only at run time, or too large,
  becomes a loop of two units per step, size / step times, and a tail of
  each narrower power of two once, where the size has that bit (a constant
  size's tail chosen at lowering, without the tests).  A forward loop's step
  takes as many copies of the two units as runtime unrolling would give a
  loop of their accesses (`anvil_opt_unroll_factor`), each two loaded before
  they are stored; a move tests
  `dst - src < size` (unsigned) and copies backward when the destination
  starts inside the source; a compare loops over words while they are
  equal, then over bytes.  Where the target's accesses of the unit advance
  their base (`anvil_arch_info_t.address_increments` and
  `address_increment_bytes`), the copy, move and fill loops count their
  passes and address pass * step, which codegen preparation's late loop
  strength reduction turns into accesses that advance and a counter (PowerPC
  `stwu` and `bdnz`, ARM64 `ldp q0, q1, [x1], #-32` in the backward move;
  its unrolled forward loop advances once a pass); elsewhere their index
  is the byte offset, which the accesses fold (x86 `(%rdi,%rcx)`).
- **routine**: a call of the module's routine for the operation
  (`anvil_module_set_mem_routine`); with none registered, or a declaration of
  another shape, or inside the routine itself, the expansion stands in.
- **native**: the operation stays for the backend, which performs it in its
  own instructions.

A volatile operation is always expanded, whatever the backend chooses (a
routine or a native form promises no access pattern); the default strategy
expands what takes at most 8 accesses and calls the routine otherwise; a
front end that registers no routine always gets inline code.  Every
instruction of the expansion and the call but the PHIs carries the
operation's source location.  The expansion's accesses carry the natural
alignment of their types (the IR has no smaller one).  Where the CPU takes
misaligned scalar loads and stores they are at any byte offset, and the
vector unit is used only where its loads and stores take any address (x86
`movups`, ARM64 NEON, PowerPC VSX `lxvd2x`; not AltiVec's `lvx`).  Where it
does not (`anvil_arch_info_t.aligned_access_bytes`, 2 on the 68000, 68010
and CPU32, 8 on ppc64le before POWER8: an access wider than a byte must sit
at a multiple of the smaller of its size and that many bytes; load combining
stays out there too) no access needs more alignment than the
ranges are known to have (the smaller of `dst_align` and `src_align`,
`dst_align` for a fill) or than a check when the loop runs establishes, and
no chunk overlaps another.  A loop over ranges aligned below that checks the
addresses when it runs: where the destination and the source agree in their
low bits (always for a fill) and the range reaches the destination's first
aligned address, it takes the bytes up to that address (each power of two of
their count once, the smallest first, so that each access is aligned) and
the rest in the widest accesses; otherwise narrow accesses throughout.  A
move from the end does the same from the destination's end, unless the
alignment and a constant size keep the end aligned; over ranges known
aligned it checks nothing, its edge being the size's low bits.  A compare
checks its first range and the second's agreement with it; a volatile one
reads bytes alone and checks nothing.

### Control Flow Instructions

Control flow instructions are **terminator instructions** - they end a basic block. Each basic block must end with exactly one terminator instruction.

**Terminator Instructions** (`ANVIL_OPF_TERMINATOR` in `src/core/op_info.c`):
- `br` - Unconditional branch (`ANVIL_OP_BR`)
- `br_cond` - Conditional branch (`ANVIL_OP_BR_COND`)
- `switch` - Multi-way branch (`ANVIL_OP_SWITCH`)
- `ret` / `ret_void` - Return from function (both are `ANVIL_OP_RET`; `ret_void`
  is simply a `ret` with no operand)

`call` is **not** a terminator; a block may contain calls followed by more
instructions and must still end with one of the terminators above.

#### br

```
br label %dest
```

Unconditional branch to block `%dest`.

**Operands:**
- `%dest`: Target block

**Result:** None (terminator)

#### br_cond

```
br_cond %cond, label %then, label %else
```

Conditional branch. If `%cond` is true, branches to `%then`, otherwise to `%else`.

**Operands:**
- `%cond`: Condition (exactly i1)
- `%then`: True branch target
- `%else`: False branch target

**Result:** None (terminator)

#### switch

```
switch %value, label %default [ %case_val, label %dest ]...
```

Multi-way branch on an integer selector. Built with `anvil_build_switch(value,
default_block)` and populated with `anvil_switch_add_case(switch, case_value,
dest)`. The default target is stored as the switch's primary successor; each case
adds a `(constant value, target block)` pair.

**Verifier rules:**
- The selector must be an integer type.
- Every case value must be a constant integer of the *same* type as the selector.
- Case values must be unique (no duplicate constants).
- The default and all case targets must be blocks of the same function.

**Result:** None (terminator)

#### call

```
%result = call %func(%arg1, %arg2, ...)
```

Calls a function.

**Operands:**
- `%func`: Function to call
- `%arg1, %arg2, ...`: Arguments

**Result:** Return value of function (void if function returns void)

What the call may do is its callee's effects (`anvil_func_set_effects`,
doc/API.md): every effect for an indirect call or a declaration without a
mask; the memory it reads or writes is any memory unless the callee touches
only memory based on its pointer arguments
(`anvil_func_set_argument_memory_only`); for a defined function, also what
the module's optimization ruled out of its body.

A call the function returns the result of (`ret` of the call's value, directly
or through a return block's PHI, or `ret void` after it) is in return
position. There is no per-call tail flag: in a function with tail calls
enabled (`anvil_func_set_tail_calls`, the default) code generation may make
such a call a jump that reuses the frame (a sibling call), and the
tail-recursion pass may make a call to the function itself a loop. A front
end whose semantics need the frame kept (a callee that returns twice, frames
walked at run time) disables them for the function.

#### ret

```
ret %val
```

Returns a value from the function.

**Operands:**
- `%val`: Value to return

**Result:** None (terminator)

#### ret_void

```
ret_void
```

Returns void from the function.

**Result:** None (terminator)

### Type Conversion Instructions

#### trunc

```
%result = trunc %val to T
```

Truncates an integer to a smaller integer type.

**Operands:**
- `%val`: Integer value
- `T`: Target type (must be smaller)

**Result:** Truncated value of type T

#### zext

```
%result = zext %val to T
```

Zero-extends an integer to a larger integer type.

**Operands:**
- `%val`: Integer value
- `T`: Target type (must be larger)

**Result:** Zero-extended value of type T

#### sext

```
%result = sext %val to T
```

Sign-extends an integer to a larger integer type.

**Operands:**
- `%val`: Integer value
- `T`: Target type (must be larger)

**Result:** Sign-extended value of type T

#### bitcast

```
%result = bitcast %val to T
```

Reinterprets the bits of a value as a different type. Types must have the same size.

**Operands:**
- `%val`: Value to cast
- `T`: Target type (same size)

**Result:** Value of type T

#### ptrtoint

```
%result = ptrtoint %ptr to T
```

Converts a pointer to an integer.

**Operands:**
- `%ptr`: Pointer value
- `T`: Integer type

**Result:** Integer value of type T

#### inttoptr

```
%result = inttoptr %val to T
```

Converts an integer to a pointer.

**Operands:**
- `%val`: Integer value
- `T`: Pointer type

**Result:** Pointer value of type T

### Miscellaneous Instructions

#### phi

```
%result = phi T [%val1, %block1], [%val2, %block2], ...
```

PHI node for SSA form. Selects a value based on which predecessor block control came from.

**Operands:**
- `T`: Result type
- `[%val, %block]` pairs: Value and corresponding predecessor block

**Result:** Selected value of type T

**Example:**
```
loop:
    %i = phi i32 [0, entry], [%i_next, loop]
    // %i is 0 if coming from entry, %i_next if coming from loop
```

**Important:** PHI nodes must appear at the beginning of a basic block, before any non-PHI instructions. The backend handles PHI resolution by emitting copy instructions before branches to the target block.

#### select

```
%result = select %cond, %then_val, %else_val
```

Selects between two values based on a condition. Like the ternary operator (`cond ? then_val : else_val`).

**Operands:**
- `%cond`: Condition (exactly i1)
- `%then_val`: Value if true
- `%else_val`: Value if false (must have the same type as `%then_val`)

**Result:** Selected value

**Example:**
```
%abs = select %is_negative, %negated, %val
```

#### rotl

```
%result = rotl i32 %value, %amount
```

`%value` rotated left by `%amount` modulo its width (`anvil_build_rotl`;
operand types as for the shifts). Legal where the backend prices it in the
scalar shape; strength reduction forms it from `(x << k) | (x >> (w - k))`.

#### ctpop / ctlz / cttz

```
%result = ctlz u64 %value
```

The number of set bits, of leading zero bits or of trailing zero bits of an
integer, in its type (`anvil_build_ctpop`, `anvil_build_ctlz`,
`anvil_build_cttz`). Zero counts its width: `ctlz u32 0` is 32 (the
operations have no undefined input). Every target computes them, with its
instructions where the CPU has them and a generic sequence otherwise; an
integer vector counts each lane, legal only where the backend prices the lane
form.

#### bswap

```
%result = bswap u32 %value
```

The bytes of a 16-, 32- or 64-bit integer in reverse order
(`anvil_build_bswap`); a vector reverses each lane's bytes where the backend
prices the lane form. A 32- or 64-bit load whose only reader is a byte swap,
or a store of one, becomes a byte-reversed access where the target prices it
(`ANVIL_VECTOR_SHAPE_LOAD`/`STORE`); volatile accesses stay as written.

#### abs

```
%result = abs i32 %value
```

The absolute value of an integer, or of each lane of an integer vector
(`anvil_build_abs`; not `i1`), wrapping: the most negative value is itself,
as `0 - x` gives. On a no-wrap `abs` of a signed type (formed from a
select whose negation is no-wrap) the result is undefined, as for any
no-wrap operation above, when the operand is the most negative value, so
the optimizer takes the result as never negative; the expansion below keeps
the flag on its subtract, and no backend reads it. On an `abs` of an
unsigned type the flag promises nothing, and no pass reads it there.
Every integer scalar lowers on every target; a vector where the backend
prices it on its lanes or prices the lane operations of
the expansion below. Where the backend does not price it (the scalar shape
for a scalar, the lane shape for a vector), the shared lowering
(`anvil_ir_legalize_operations`, before a function lowers) writes
`(x ^ s) - s`, `s` the sign mask of x: `x >> (w - 1)` arithmetic (every
scalar, register pairs included), for lanes without that shift `x < 0`
(signed lanes) or `0 - (x >>u (w - 1))`, zero being `x ^ x`, or for
unsigned lanes `x >=u` a broadcast of the sign bit (x86 bytes before
SSSE3: `pminub`+`pcmpeqb`). A shift's or rotate's count held in a register
pair counts by its low word, a lane shift's one count too.
`anvil_opt_fold_select` (constant folding and the if-conversion of
`simplify_cfg`) forms it from `select(x < 0, -x, x)` and its spellings
(`x <= 0`, `x > 0`, `x >= 0` with the arms swapped, 0 on either side, the
compare on the value x sign-extends) where the target prices it, and
writes the same expansion where it does not. The loop vectorizer computes it in the
lanes, also on narrow lanes C widened by a sign extension (the low bits of
`|sext(x)|` are the lane's wrapping absolute value). Constant folding and
known bits (a clear sign bit keeps the value; otherwise the low zeros and
the lowest one survive) cover it.

#### add_sat_u / add_sat_s / sub_sat_u / sub_sat_s

```
%result = add_sat_u <16 x u8> %a, %b
```

The exact sum or difference clamped to the integer type's range, unsigned
or signed (`anvil_build_saturating`; unsigned 8-bit 250 + 10 is 255). Integer
scalars or vectors of one type; legal only where the backend prices the
operation.

#### accum_zext / accum_sext

```
%result = accum_zext <M x T> %acc, <N x U> %lanes
```

`%acc` plus every lane of `%lanes`, zero- or sign-extended to `T`
(`anvil_build_accumulate`). `%lanes` is an integer vector of `%acc`'s size
with N = 2, 4 or 8 times M lanes. Which lanes of `%lanes` add into which lane
of `%acc` is the target's choice: only the sum of all of the result's lanes
is defined, which is what a reduction needs. Legal only where the backend
prices it for `%acc`'s type and the shape `ANVIL_VECTOR_SHAPE_WIDEN2/4/8`.

#### dot_zext / dot_sext / dot_zext_sext

```
%result = dot_sext <4 x i32> %acc, <16 x i8> %a, <16 x i8> %b
```

`%acc` plus the products of the lanes of `%a` and `%b`, each lane extended
to `%acc`'s lane width first: both zero-extended (`dot_zext`), both
sign-extended (`dot_sext`), or `%a`'s zero- and `%b`'s sign-extended
(`dot_zext_sext`) (`anvil_build_dot_accumulate`). `%a` and `%b` are integer
vectors of one type, `%acc`'s size with 2 or 4 times its lanes; the products
and their sums wrap at `%acc`'s lane width. As for `accum_zext`, which
products add into which lane of `%acc` is the target's choice: only the sum
of all of the result's lanes is defined. Legal only where the backend prices
it for `%acc`'s type and the shape `ANVIL_VECTOR_SHAPE_WIDEN2/4`; the
verifier checks the types, and a form the target does not price fails at
code generation (doc/REVIEW.md V10).

#### smin / smax / umin / umax

```
%result = smin <4 x i32> %a, %b
```

The smaller or larger of two integers, compared as signed or unsigned
(`anvil_build_min_max`). Integer scalars or vectors of one type; legal only
where the backend prices the operation (`ANVIL_VECTOR_SHAPE_SCALAR` for a
scalar). Constant folding forms it from `select (cmp a, b), a, b` and its
mirrored forms (see doc/OPTIMIZATION.md).

#### widen_low / widen_high / narrow

```
%low  = widen_low sext <8 x i16> %bytes          ; %bytes: <16 x i8>
%high = widen_high sext <8 x i16> %bytes
%back = narrow trunc <16 x i8> %low, %high
```

Lanes changing width; the instruction carries a lane cast (`lane_cast`, the
operation named after the opcode in the text form).

- `widen_low` / `widen_high` (`anvil_build_widen`): the low or high half of
  the operand's lanes, each converted to a lane twice as wide. The result is
  a vector of the operand's size with half its lanes. The cast is `zext`,
  `sext`, `fpext`, `sitofp`, `uitofp`, `fptosi` or `fptoui`.
- `narrow` (`anvil_build_narrow`): the lanes of the first operand then those
  of the second (one vector type), each converted to a lane half as wide.
  The result is a vector of the same size with twice the lanes. The cast is
  `trunc` (the low bits), `fptrunc`, `fptosi`, `fptoui`, `sitofp` or
  `uitofp`.

Each lane follows the scalar cast's rules for the two lane types. Legal only
where the backend prices the cast on the result type in the shape
`ANVIL_VECTOR_SHAPE_WIDEN_LOW`, `ANVIL_VECTOR_SHAPE_WIDEN_HIGH` or
`ANVIL_VECTOR_SHAPE_NARROW`. The loop vectorizer builds them for loops whose
lanes change width.

#### splat

```
%result = splat <N x T> %scalar
```

A vector with `%scalar` in every lane (`anvil_build_splat`). `%scalar` has the
vector's element type. Like every vector operation it is legal only where the
backend's `vector_operation_cost` accepts it for that vector type; the
optimizer asks before creating one.

#### reduce_add / reduce_and / reduce_or / reduce_xor / reduce_mul / reduce_smin / reduce_smax / reduce_umin / reduce_umax / reduce_fadd

```
%sum = reduce_add <4 x i32> %v                    ; %sum: i32
```

Every lane of the vector combined into one value of the lane type
(`anvil_build_reduce`): the wrapping sum (`reduce_add`), the bitwise and,
or and xor, the wrapping product (`reduce_mul`), the signed or unsigned
minimum or maximum, all of integer lanes, or the sum of floating-point lanes
(`reduce_fadd`) in an unspecified order, which only code allowed to
reassociate FP addition may use. `reduce_or` of a lane mask is nonzero
exactly when some lane is set. Legal only where the backend prices the
operation on the vector type; the loop vectorizer reduces its accumulators
with them.

#### masked_load, masked_store

```
%result = masked_load <N x T> %ptr, %control
masked_store %value, %ptr, %control
```

An access of some lanes of a vector at `%ptr`, a pointer to `<N x T>`
(`anvil_build_masked_load`, `anvil_build_masked_store`). `%control` is a 32-
or 64-bit integer count from 0 to N, selecting lanes 0 to count - 1 (a larger
count is undefined), or the vector's lane mask (`anvil_type_vector_mask`, each
lane all ones or zero), selecting the lanes that are all ones. The other lanes
touch no memory and cannot fault; a load gives them zero. The passes treat
either as an access of the whole vector that nothing forwards or promotes.
Legal only where the backend prices the form: a count as
`ANVIL_VECTOR_SHAPE_UNIFORM`, a mask as `ANVIL_VECTOR_SHAPE_LANES`
(`anvil_vector_shape_cost` on the vector type); code generation fails on a
form the CPU lacks. The loop vectorizer runs a loop's last partial vector this
way.

## Floating-Point Instructions

Unless an operation says otherwise, binary FP arithmetic uses IEEE-754
round-to-nearest, ties-to-even at the declared `f32`/`f64` precision. NaNs,
infinities and signed zero follow IEEE-754 value semantics. Whether the
floating-point environment (exception flags, rounding mode, enabled traps)
is observable is the function's setting (`anvil_func_set_fp_environment_access`,
see [API.md](API.md)): accessed, the operations that touch it (`fadd`,
`fsub`, `fmul`, `fdiv`, `fsqrt`, `fma`, `reduce_fadd`, the FP conversions
and `fcmp`) run only where and as often as the program runs them, so the
flags they raise and the rounding mode they read are the program's; not
accessed (the default), they run in the default environment and may be
computed speculatively or dropped when unused. Either way, optimizations fold constant operands in the documented
rounding mode, and a folded operation raises no flag where it would have
run (`1.0 / 0.0` raises no divide-by-zero): a dynamic rounding mode or the
flags of constant operands need future constrained FP operations.

### Arithmetic

#### fadd

```
%result = fadd %lhs, %rhs
```

Floating-point addition.

**Operands:**
- `%lhs`: Left operand (f32 or f64)
- `%rhs`: Right operand (same type)

**Result:** Same type as operands

#### fsub

```
%result = fsub %lhs, %rhs
```

Floating-point subtraction.

#### fmul

```
%result = fmul %lhs, %rhs
```

Floating-point multiplication.

#### fdiv

```
%result = fdiv %lhs, %rhs
```

Floating-point division.

#### fneg

```
%result = fneg %val
```

Floating-point negation.

#### fabs

```
%result = fabs %val
```

Floating-point absolute value.

#### fsqrt

```
%result = fsqrt %val
```

IEEE-754 square root of an FP scalar or vector, correctly rounded: NaN for a
negative operand, `-0` for `-0` (`anvil_build_fsqrt`). Like `fma`, legal only
where the backend prices it (`anvil_vector_shape_cost` with
`ANVIL_VECTOR_SHAPE_SCALAR` for a scalar); a front end asks first and, where
its language's routine has more to do (C's `sqrt` may set `errno`), keeps
that work around the operation (a library call when the operand is below
zero: a test constant folding removes for an operand never ordered below
zero, doc/OPTIMIZATION.md "Constant Folding").  The exception is the m68k's
68881 models (68020, 68030), whose FPU rounds every operation, this one
included, to extended precision before the result is rounded to its own
format (doc/BACKENDS.md, "m68k Backend Implementation Notes"; REVIEW R106).

### Comparison

#### fcmp

```
%result = fcmp oeq %lhs, %rhs
```

Floating-point comparison. Returns `i1` and requires same-typed `f32` or `f64`
operands. Predicates are `false`, `oeq`, `ogt`, `oge`, `olt`, `ole`, `one`,
`ord`, `ueq`, `ugt`, `uge`, `ult`, `ule`, `une`, `uno`, and `true`. Ordered
predicates are false on NaN; unordered predicates are true when either operand
is NaN.

FCMP touches the binary floating-point environment as the arithmetic
does (a hexadecimal FP compare touches nothing: that format has no NaN):
every binary FP compare raises the invalid exception on a signaling NaN, and
an order relation (`ogt`, `oge`, `olt`, `ole`, and the unordered forms the
targets print as their inverse) may raise it on a quiet one too, so
in a function that reads the environment (`anvil_func_set_fp_environment_access`)
a compare is neither dropped nor computed ahead of a branch, and an equal
one merges into it only where no observable call between may clear the
flag the second raises; `false` and `true` fold without evaluating their
operands.

### Conversions

#### fptrunc

```
%result = fptrunc %val to f32
```

Truncates f64 to f32.

#### fpext

```
%result = fpext %val to f64
```

Extends f32 to f64.

#### fptosi

```
%result = fptosi %val to T
```

Converts floating-point to signed integer, rounding toward zero. A NaN or a
value outside `T`'s range gives an unspecified value of `T` and raises the
invalid exception, which traps nowhere in the default environment: the
conversion is no undefined behaviour, so where the function does not read
the environment it may run where the program would not (hoisted out of a
loop).

**Operands:**
- `%val`: Float value (f32 or f64)
- `T`: Target integer type (i32, i64, etc.)

#### fptoui

```
%result = fptoui %val to T
```

Converts floating-point to unsigned integer, rounding toward zero; out of
range or a NaN as `fptosi`.

#### sitofp

```
%result = sitofp %val to T
```

Converts signed integer to floating-point.

**Operands:**
- `%val`: Signed integer value (`i1` is unsigned: it converts with `uitofp`
  to 0.0 or 1.0, or with `sext` to a signed type first for 0.0 or -1.0)
- `T`: Target float type (f32 or f64)

#### uitofp

```
%result = uitofp %val to T
```

Converts unsigned integer to floating-point.

Every conversion above, and `trunc`, `zext` and `sext`, also converts a
vector lane by lane into a vector of as many lanes (`sitofp <4 x f32>` of a
`<4 x i32>`); `bitcast` of a vector needs only an equal size. Like every
vector operation, a lane conversion is legal where the backend prices it
(`ANVIL_VECTOR_SHAPE_LANES` for vectors of one lane width); lanes changing
width otherwise go through `widen_low`, `widen_high` and `narrow`.

### Floating-Point Example

```
define f64 @circle_area(f64 %radius) {
entry:
    %pi = const_f64 3.14159265358979
    %r2 = fmul %radius, %radius
    %area = fmul %pi, %r2
    ret %area
}
```

## Decimal Arithmetic

Decimal operations work on decimals in storage: each operand is a pointer
to a decimal and the decimal type it holds, of 31 digits at most (18 for a
conversion to or from an integer), and the receiver may overlap an operand.

| Builder | Result |
|---------|--------|
| `anvil_build_decimal_add(ctx, d, dt, a, at, b, bt, name)` | `*d = *a + *b`; an `i32`, nonzero when high-order digits were lost |
| `anvil_build_decimal_sub`, `anvil_build_decimal_mul` | `*d = *a - *b`, `*d = *a * *b`; the same `i32` |
| `anvil_build_decimal_div` | `*d = *a / *b`, the quotient truncated at `d`'s scale; nonzero also for a zero divisor, `*d` then unchanged |
| `anvil_build_decimal_move(ctx, d, dt, s, st, name)` | `*s` stored into `*d` (another encoding, precision or scale); the same `i32` |
| `anvil_build_decimal_compare(ctx, a, at, b, bt, name)` | an `i32`: -1, 0 or 1 as `*a` is less than, equal to or greater than `*b` |
| `anvil_build_decimal_to_int(ctx, s, st, name)` | an `i64`: the digits of `*s` as an integer (the value times 10^scale) |
| `anvil_build_decimal_from_int(ctx, d, dt, v, name)` | the `i64` `v` as the digits of `*d` (the value `v` / 10^scale); the overflow `i32` |

The arithmetic is exact on the operands' values; the exact result is
brought to the receiver's scale by dropping the digits past it (toward
zero), then to its precision by dropping high-order digits, which the
result reports. An unsigned receiver takes the magnitude; a zero is stored
positive. Invalid digits, signs or zones give an unspecified result (a data
exception on SystemZ; POWER's `bcdcfz.` rejects a zone the routine would
ignore).

An operation is a call of a run-time routine, declared in the module on
first use: `__anvil_decimal_add`, `_sub`, `_mul`, `_div`, `_move`,
`_compare`, `_to_int`, `_from_int`. Each operand is passed as its pointer and
an `i32` descriptor (precision in bits 0-7, scale in bits 8-15, the encoding
in bits 16-23, bit 24 for a signed decimal), then the `i64` of `from_int`. A
program links `runtime/anvil_decimal.c` (freestanding C11, built for the
target), which works on the packed digits a word at a time; to every pass a
call that remains is a call, so nothing moves memory across it. A target with
decimal instructions performs the shapes they take itself: the SystemZ
family uses `ZAP`, `AP`, `SP`, `MP`, `DP`, `CP`, `SRP`, `PACK`, `UNPK`, `CVB`,
`CVBG` and `CVDG` (doc/MAINFRAME.md, "Decimal arithmetic"), and calls the
routine for the others. From `ANVIL_OPT_BASIC`, before the optimizer, a sum,
difference, move or comparison of packed fields of 8 bytes at most becomes
loads, integer arithmetic on the digits and stores where the backend lowers
it so (`anvil_backend_ops_t.decimal_lowering`; every target but the SystemZ
family, doc/BACKENDS.md, "Decimal arithmetic"): the passes then see its
accesses like any others. For the operations that expansion does not take
(zoned operands, products, quotients and conversions, fields past 8 bytes
or digits past 15 once aligned, or at `ANVIL_OPT_NONE`), PowerPC chooses by the CPU's
features: POWER8 (`ANVIL_FEATURE_PPC_POWER8_VEC`) adds, subtracts and
compares packed operands in `bcdadd.`/`bcdsub.`, POWER9 also converts zoned
operands and integers, and a move between packed operands is shifts in
registers on every 64-bit CPU (doc/BACKENDS.md, "Decimal arithmetic"). x86,
ARM64 and m68k have no packed-decimal instructions they use.
`tests/decimal_regression.c` checks the bytes and the code on every target;
`tests/run_decimal_runtime.sh` runs the operations, unoptimized and at -O2,
on x86-64, i386, Win64, ARM64, PowerPC (also under qemu's POWER8 and POWER9)
and every m68k model qemu emulates.

## Well-Formedness Rules

### Basic Block Rules

1. Every basic block must end with a terminator instruction (br, br_cond, ret, ret_void)
2. Terminator instructions can only appear at the end of a block
3. Every basic block must be reachable from the entry block
4. A block may be marked cold (`anvil_block_set_cold`): it rarely runs, as an
   error or fallback path does. Only placement changes: back ends lay cold
   blocks, and the blocks only they lead to, after the rest of the function.
   The IR dump notes `; cold` on its label. A block calling a cold or
   noreturn function (`anvil_func_set_cold`, `anvil_func_set_noreturn`, which
   the dump notes after the function's parameters), and one every successor
   of which is such a block, is cold too (`anvil_branch_cold_blocks`).
5. A conditional branch or switch may carry branch weights
   (`anvil_block_set_branch_weights`, `anvil_block_set_branch_hint`), one
   per successor in the order `anvil_terminator_successor_count` numbers
   them (a branch: true then false; a switch: the default, then the cases).
   They count only while their number matches the successors. The rule for
   passes lives in the helpers that rewrite branches: `anvil_branch_swap_targets`
   swaps targets and weights together, `anvil_branch_drop_weights` drops them
   where a branch becomes a jump or a switch gains a case, and
   `anvil_instr_copy_attributes` copies them with an instruction (inlining,
   unrolling, duplication). Merging a block into its only predecessor keeps
   it cold when either was.

### SSA Rules

1. Every value must be defined before it is used
2. Every value must be defined exactly once
3. PHI nodes must have an incoming value for every predecessor block
4. PHI nodes must be at the beginning of a block (before non-PHI instructions)

### Type Rules

1. Operands must have compatible types for each operation
2. Comparison operands must have the same type
3. Store value type must match pointer element type
4. Function call arguments must match parameter types

## Source Locations

A module holds a debug file table (`anvil_module_add_debug_file`): source
files numbered from 1, each a name and an optional directory. Every
instruction and every function carries a location `anvil_debug_loc_t`: a file
of that table, a line and a column (both from 1, 0 when not known). File 0 is
no location, with line and column 0. The verifier rejects a location naming a
file the module does not hold, and line or column numbers without a file.

The builder gives each instruction it inserts its current location
(`anvil_set_debug_loc`); `anvil_func_set_debug_loc` places the function itself
(its declaration: the line its prologue maps to). Debug types, a function's
source type, and the variables living in an ALLOCA's memory or a global are
described apart from the IR (doc/API.md, "Debug types and variables"); they
add no instruction and no operand. Locations only describe the
code: no pass reads them to decide a transformation, and a module without
debug files compiles to the same output as before they existed.

The optimizer keeps them (doc/OPTIMIZATION.md, "Source locations"):

- An instruction that replaces or expands another takes that one's location;
  a copy (unrolling, inlining, loop versions) keeps its original's.
- An instruction moved (hoisted, sunk, merged into another block) keeps its
  own.
- Where several instructions become one (CSE, value numbering, load
  elimination), the one that stays keeps its own location: the choice is the
  pass's deterministic choice of the instruction to keep.
- PHIs a pass creates, and control flow it builds in blocks of its own
  (preheaders, loop versions' tests, promoted values' joins), have no
  location; code a pass places before a block's terminator takes the
  terminator's.
- An inlined body keeps the callee's lines; the call it replaces gives its
  location to the branch into that body. Where it was inlined
  (`DW_TAG_inlined_subroutine`) is not recorded (doc/REVIEW.md, R141).

Code generation carries the locations to MachineIR and into the line table
the GNU-syntax printers write (doc/BACKENDS.md, "Debug Information").

## Example IR

### Simple Addition Function

```
define i32 @add(i32 %a, i32 %b) {
entry:
    %result = add %a, %b
    ret %result
}
```

### Conditional

```
define i32 @max(i32 %a, i32 %b) {
entry:
    %cmp = cmp_gt %a, %b
    br_cond %cmp, label %then, label %else

then:
    br label %merge

else:
    br label %merge

merge:
    %result = phi i32 [%a, %then], [%b, %else]
    ret %result
}
```

### Loop

```
define i32 @sum_to_n(i32 %n) {
entry:
    br label %loop

loop:
    %i = phi i32 [0, %entry], [%i_next, %loop]
    %sum = phi i32 [0, %entry], [%sum_next, %loop]
    %cmp = cmp_lt %i, %n
    br_cond %cmp, label %body, label %exit

body:
    %sum_next = add %sum, %i
    %i_next = add %i, 1
    br label %loop

exit:
    ret %sum
}
```

### Memory Access

```
define void @swap(ptr<i32> %a, ptr<i32> %b) {
entry:
    %tmp_a = load %a
    %tmp_b = load %b
    store %tmp_b, %a
    store %tmp_a, %b
    ret_void
}
```

### Struct Access

```
// struct Point { int x, y; };

define i32 @get_y(ptr<{i32, i32}> %p) {
entry:
    %y_ptr = gep ptr<i32> source {i32, i32} %p, 0, 1
    %y = load %y_ptr
    ret %y
}
```

GEP is a typed walk. Index zero is the pointer step and is scaled by the source
element's allocation size. Each later array index is scaled by its element
size; each later struct index must be constant and contributes the field's
DataLayout offset. The result is `ptr<final-walked-type>`. The verifier rejects
a mismatched source/base, dynamic struct field, invalid aggregate walk or a
manually corrupted result type. `struct_gep` is the one-field convenience form
and requires a base `ptr<the same struct>`.

## Lowering to Assembly

The backend lowers IR to target assembly:

1. **Instruction Selection**: Map IR operations to target instructions
2. **Register Allocation**: Assign values to registers (currently simple: use fixed registers)
3. **Code Emission**: Generate assembly text

### Example Lowering (x86-64)

IR:
```
%result = add %a, %b
ret %result
```

x86-64 Assembly:
```asm
    movl    %edi, %eax      ; Load %a (first param in EDI)
    addl    %esi, %eax      ; Add %b (second param in ESI)
    ret                      ; Return (result in EAX)
```

### Example Lowering (S/370)

IR:
```
%result = add %a, %b
ret %result
```

S/370 Assembly:
```asm
         L     R14,0(,R1)       Load addr of param 0 from the list
         N     R14,=X'7FFFFFFF' Clear VL bit
         L     R2,0(,R14)       Load param value
         L     R3,4(,R1)        Load addr of param 1
         N     R3,=X'7FFFFFFF'  Clear VL bit
         AL    R2,0(,R3)        Add param 1 in place (logical: no overflow interrupt)
         LR    R15,R2           Result in R15
         ... epilogue ...
         BR    R14              Return
```

### Example Lowering (ARM64)

IR:
```
%result = add %a, %b
ret %result
```

ARM64 Assembly (Linux):
```asm
        mov x19, x0             ; Copy ABI argument into allocated vreg
        mov x20, x1             ; Copy ABI argument into allocated vreg
        add x21, x19, x20       ; Add allocated MachineIR values
        mov x0, x21             ; Move result to ABI return register
        ldp x29, x30, [sp], #16 ; Restore frame pointer and link register
        ret                     ; Return
```

ARM64 Assembly (macOS/Darwin):
```asm
        mov x19, x0             ; Copy ABI argument into allocated vreg
        mov x20, x1             ; Copy ABI argument into allocated vreg
        add x21, x19, x20       ; Add allocated MachineIR values
        mov x0, x21             ; Move result to ABI return register
        ldp x29, x30, [sp], #16 ; Restore frame pointer and link register
        ret                     ; Return
```

**Note:** ARM64 no longer uses the old stack-slot-for-every-SSA-value approach.
It lowers source IR to MachineIR, applies fixed ABI register constraints,
allocates virtual registers with the shared linear-scan allocator, materializes
spills when needed, and emits assembly from allocated MachineIR. Exact physical
register choices can vary with register allocation.

## IR Debug/Dump API

ANVIL provides functions for inspecting IR structures, which is invaluable for debugging and understanding the generated IR.

### Printing IR

The debug API is automatically included via `anvil.h`:

```c
#include <anvil/anvil.h>

// Print module IR to stdout
anvil_print_module(mod);

// Print function IR to stdout
anvil_print_func(func);

// Print single instruction to stdout
anvil_print_instr(instr);
```

### Dumping to FILE*

For custom output destinations:

```c
// Dump to stderr for debugging
anvil_dump_module(stderr, mod);
anvil_dump_func(stderr, func);
anvil_dump_block(stderr, block);
anvil_dump_instr(stderr, instr);
anvil_dump_value(stderr, val);
anvil_dump_type(stderr, type);

// Dump to file
FILE *f = fopen("ir_dump.txt", "w");
anvil_dump_module(f, mod);
fclose(f);
```

### Converting to String

For programmatic manipulation:

```c
// Get IR as string (caller must free)
char *ir_str = anvil_module_to_string(mod);
printf("IR length: %zu bytes\n", strlen(ir_str));
free(ir_str);

// Get function IR as string
char *func_str = anvil_func_to_string(func);
// ... use func_str ...
free(func_str);
```

### Output Format

The IR dump format is human-readable and similar to LLVM IR:

```
; ModuleID = 'my_module'
; Functions: 2, Globals: 1

@counter = external global i32 42

define external i32 @factorial(i32 %arg0) {
; Stack size: 0 bytes, max call args: 1
entry:
    %cmp = cmp_le i8 %arg0, 1
    br_cond %cmp, label %base_case, label %recurse

recurse:
    %n_minus_1 = sub i32 %arg0, 1
    %rec_result = call i32 @factorial, %n_minus_1
    %product = mul i32 %arg0, %rec_result
    ret %product

base_case:
    ret 1

}

define external i32 @test_func(i32 %arg0, i32 %arg1) {
; Stack size: 0 bytes, max call args: 0
entry:
    %cmp = cmp_gt i8 %arg0, %arg1
    br_cond %cmp, label %then, label %else

then:
    %sum = add i32 %arg0, %arg1
    br label %merge

else:
    %diff = sub i32 %arg0, %arg1
    br label %merge

merge:
    %result = phi i32 %sum, %diff [%sum, %then] [%diff, %else]
    ret %result

}
```

### Format Details

| Element | Format | Example |
|---------|--------|---------|
| Module header | `; ModuleID = 'name'` | `; ModuleID = 'my_module'` |
| Global variable | `@name = linkage global type [init]` | `@counter = external global i32 42` |
| Function definition | `define linkage type @name(params)`, then ` cold` and ` noreturn` when set | `define external i32 @factorial(i32 %arg0)` |
| Basic block | `label:` | `entry:` |
| Instruction | `%result = op type operands` | `%sum = add i32 %a, %b` |
| Branch | `br label %target` | `br label %loop` |
| Conditional branch | `br_cond %cond, label %t, label %f` | `br_cond %cmp, label %then, label %else` |
| Branch weights | ` ; weights w, ...` last on a `br_cond` or `switch` line (true side first; a switch's default first) | `br_cond %cmp, label %then, label %else ; weights 1, 2000` |
| PHI node | `%r = phi type [val, block]...` | `%i = phi i32 [0, %entry], [%next, %loop]` |
| Return | `ret value` or `ret_void` | `ret %result` |
| Debug file | `; debug file N: "name" in "directory"` (after the header) | `; debug file 1: "main.c" in "/src"` |
| Source location | ` !loc(file:line:column)` at the end of an instruction (before its weights) or a function header | `%sum = add i32 %a, %b !loc(1:4:9)` |

## Advanced Examples

### Recursive Factorial

```
define i32 @factorial(i32 %n) {
entry:
    %cmp = cmp_le %n, 1
    br_cond %cmp, label %base, label %recurse

base:
    ret 1

recurse:
    %n_minus_1 = sub %n, 1
    %rec = call @factorial(%n_minus_1)
    %result = mul %n, %rec
    ret %result
}
```

### Array Sum with Loop

```
define i32 @sum_array(ptr<i32> %arr, i32 %len) {
entry:
    br label %loop

loop:
    %i = phi i32 [0, %entry], [%i_next, %body]
    %sum = phi i32 [0, %entry], [%sum_next, %body]
    %cmp = cmp_lt %i, %len
    br_cond %cmp, label %body, label %exit

body:
    %ptr = gep %arr, %i
    %val = load %ptr
    %sum_next = add %sum, %val
    %i_next = add %i, 1
    br label %loop

exit:
    ret %sum
}
```

### Struct Field Access

```
// struct Point { int x; int y; };

define i32 @distance_squared(ptr<{i32, i32}> %p1, ptr<{i32, i32}> %p2) {
entry:
    ; Load p1.x and p1.y
    %p1_x_ptr = struct_gep %p1, 0
    %p1_y_ptr = struct_gep %p1, 1
    %p1_x = load %p1_x_ptr
    %p1_y = load %p1_y_ptr
    
    ; Load p2.x and p2.y
    %p2_x_ptr = struct_gep %p2, 0
    %p2_y_ptr = struct_gep %p2, 1
    %p2_x = load %p2_x_ptr
    %p2_y = load %p2_y_ptr
    
    ; Compute (p2.x - p1.x)^2 + (p2.y - p1.y)^2
    %dx = sub %p2_x, %p1_x
    %dy = sub %p2_y, %p1_y
    %dx2 = mul %dx, %dx
    %dy2 = mul %dy, %dy
    %result = add %dx2, %dy2
    ret %result
}
```

### Calling External Functions

```
; Declare external function (malloc)
declare ptr<i8> @malloc(i64)

define ptr<i32> @alloc_array(i32 %count) {
entry:
    ; Calculate size: count * sizeof(i32)
    %count64 = zext %count to i64
    %size = mul %count64, 4
    
    ; Call malloc
    %mem = call @malloc(%size)
    
    ; Cast to i32*
    %result = bitcast %mem to ptr<i32>
    ret %result
}
```

### Conditional with Select

```
define i32 @abs(i32 %x) {
entry:
    %zero = const_i32 0
    %is_neg = cmp_lt %x, %zero
    %negated = neg %x
    %result = select %is_neg, %negated, %x
    ret %result
}
```

## Value Kinds

ANVIL IR values can be one of several kinds:

| Kind | Description | Example |
|------|-------------|---------|
| `ANVIL_VAL_CONST_INT` | Integer constant | `42`, `-1` |
| `ANVIL_VAL_CONST_FLOAT` | Float constant | `3.14`, `2.718` |
| `ANVIL_VAL_CONST_DECIMAL` | Decimal constant | `"123.45"` |
| `ANVIL_VAL_CONST_NULL` | Null pointer | `null` |
| `ANVIL_VAL_CONST_STRING` | String constant | `"hello"` |
| `ANVIL_VAL_CONST_ARRAY` | Array constant | `[1, 2, 3]` |
| `ANVIL_VAL_CONST_ZERO` | Array or record of zero bytes (`anvil_const_zero`, for one that holds no decimal) | `zeroinitializer` |
| `ANVIL_VAL_GLOBAL` | Global variable | `@counter` |
| `ANVIL_VAL_FUNC` | Function reference | `@factorial` |
| `ANVIL_VAL_PARAM` | Function parameter | `%arg0` |
| `ANVIL_VAL_INSTR` | Instruction result | `%result` |
| `ANVIL_VAL_BLOCK` | Basic block reference | `label %loop` |

## Linkage Types

| Linkage | Description |
|---------|-------------|
| `ANVIL_LINK_INTERNAL` | Internal/static linkage (only visible within module) |
| `ANVIL_LINK_EXTERNAL` | External linkage (visible outside module) |
| `ANVIL_LINK_WEAK` | Weak linkage |
| `ANVIL_LINK_COMMON` | Common linkage |

## IR Operations Summary

| Category | Operations |
|----------|------------|
| **Arithmetic** | add, sub, mul, umulh, smulh, sdiv, udiv, smod, umod, neg, abs |
| **Bitwise** | and, or, xor, not, shl, shr, sar, rotl |
| **Comparison** | cmp_eq, cmp_ne, cmp_lt, cmp_le, cmp_gt, cmp_ge, cmp_ult, cmp_ule, cmp_ugt, cmp_uge |
| **Memory** | alloca (incl. dynamic), stack_save, stack_restore, load, store, gep, struct_gep |
| **Control Flow** | br, br_cond, switch, call, ret (ret_void is ret with no operand) |
| **Type Conversion** | trunc, zext, sext, bitcast, ptrtoint, inttoptr |
| **Floating-Point** | fadd, fsub, fmul, fdiv, fneg, fabs, fsqrt, fma, fcmp |
| **FP Conversion** | fptrunc, fpext, fptosi, fptoui, sitofp, uitofp |
| **Miscellaneous** | phi, select, nop |
| **Vector** | splat, widen_low, widen_high, narrow, masked_load, masked_store; arithmetic, conversions, load and store on `<N x T>` |
| **Reduction** | reduce_add, reduce_and, reduce_or, reduce_xor, reduce_mul, reduce_smin, reduce_smax, reduce_umin, reduce_umax, reduce_fadd |
| **Minimum/maximum** | smin, smax, umin, umax |

`ANVIL_OP_NOP` is the canonical zero-operand, zero-result semantic no-op. Passes
normally erase instructions directly; NOP exists for explicit padding/testing
and may be removed without changing program behavior.
