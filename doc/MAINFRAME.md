# SystemZ family backends

`src/backend/systemz/` contains the compiler family for the S/370 lineage.
The directory name groups related instruction encodings and lowering rules; it
does not make S/370 a 64-bit target. S/370, S/370-XA, S/390 and z/Architecture
remain separate targets with separate descriptors and capability limits.

The historical public `anvil_mainframe_*` API and `anvil_mainframe_mir.h` header
are retained for source compatibility. There is no target named `mainframe`.

## Source ownership

```text
src/backend/systemz/
    systemz_internal.h       Internal component contracts and emission state
    systemz_target.c         Descriptor lookup and common register pools
    systemz_lower.c          Source IR to MIR, including 32-bit wide-value lowering
    systemz_legal.c          MIR legality and register-allocation bridge
    systemz_scalar.c         Scalar operations every variant prices by CPU feature (MR, LPR; LPGR, RLL, RLLG, MLR, MLGR, MGRK on z/Architecture)
    systemz_codegen.c        Configuration validation and pipeline orchestration
    targets/
        s370.c              S/370 identity, capabilities and policy binding
        s370_xa.c           S/370-XA identity, capabilities and policy binding
        s390.c              S/390 identity, capabilities and policy binding
        zarch.c             z/Architecture identity, capabilities and policy binding
    abi/
        mvs_arena_31.c       ANVIL 32-bit save-area prologue and epilogue
        mvs_arena_64.c       ANVIL 64-bit save-area prologue and epilogue
    asm/
        hlasm.c             Allocated MIR instructions and HLASM function emission
        hlasm_data.c        Global storage and initializer encoding
        hlasm_names.c       Symbol spelling
        hlasm_dispatch.c    HLASM printer vtable and module terminator
```

`systemz_abi_ops_t` selects linkage entry/exit behavior.
`systemz_asm_ops_t` selects function/data printing and module termination.
Descriptors bind these policies explicitly. The current linkage routines print
HLASM and are only paired with that printer. Adding GAS requires implementing
that printer and the corresponding linkage emission; adding an OS ABI also
requires argument classification, register preservation and frame management.
Changing a descriptor string does not implement either capability.

Instruction-width decisions use descriptor capabilities. Architecture and host
selection do not use conditional compilation in these components. No component
includes another component's `.c` file.

## Implemented target profiles

These are ANVIL's current profiles, not a claim that every historical processor
in each family implements all of the profile's facilities.

| Target | Pointer storage | Address bits | GPR width | FPR profile | Default FP | AMODE / RMODE |
|---|---:|---:|---:|---|---|---|
| S/370 | 4 bytes | 24 | 32 | F0, F2, F4, F6 | HFP | 24 / 24 |
| S/370-XA | 4 bytes | 31 | 32 | F0, F2, F4, F6 | HFP | 31 / ANY |
| S/390 | 4 bytes | 31 | 32 | 16 registers | HFP | 31 / ANY |
| z/Architecture | 8 bytes | 64 | 64 | 16 registers | HFP / IEEE | 64 / ANY |

A z/Architecture CPU model (`z900` to `z17`) also runs the S/390 target: the
code is then AMODE 31 in z/Architecture mode, with 32-bit pointers and the
model's facilities, as z/OS runs AMODE 31 programs on current machines.

The CPU catalogue gives each model its facilities as the Principles of
Operation (SA22-7832) lists them, checked against LLVM's
`SystemZProcessors.td` (`llvm-mc -mcpu=X`) where LLVM models them: the
ESA/390 G1-G4 have the relative-and-immediate, string (`CLST`, `MVST`,
`SRST`) and compare-and-move-extended (`CLCLE`, `MVCLE`) facilities; the G5
and G6 add BFP and the HFP extensions (the z900 has the same set); the z990
long displacements and HFP multiply-add; the z9 extended immediates and DFP;
the z10 the general-instructions extension and `EXRL`; the z196
distinct operands, high word, interlocked access 1, load/store on condition,
population count and the floating-point extension; the zEC12
miscellaneous extensions, interlocked access 2 and DFP zoned conversion; the
z13 the vector facility, load/store on condition 2, DFP packed conversion
and load-and-zero-rightmost-byte; the z14 vector enhancements 1, vector
packed decimal and miscellaneous extensions 2; the z15 vector enhancements 2,
the packed-decimal enhancement and miscellaneous extensions 3; the z16 NNPA
and packed-decimal enhancement 2; the z17 (arch15) vector enhancements 3,
packed-decimal enhancement 3 and miscellaneous extensions 4. GCC's level
names (`arch5` for the z900 to `arch15` for the z17) and `zEC12` name the
same models.

All four have real lowering, legality checking, allocation, spilling and text
emission. Their validation is materially weaker than the execution coverage for
x86-64 and AArch64. Atomics, SIMD and native variadic ABI support are not supplied
by this family. CPU model/facility gating still needs a systematic audit.

## Architecture, linkage and assembler are separate contracts

The ISA does not prescribe an upward-growing C stack, R1 parameter lists or
HLASM syntax. Those choices belong to an execution environment and its tools.
The `ANVIL_STACK_UP` metadata describes ANVIL's current arena convention.

IBM defines AMODE as addressing mode and RMODE as residence mode. In particular,
`RMODE ANY` means 31-bit residence, even alongside `AMODE 64`; it does not mean
unrestricted 64-bit residence. See the [HLASM AMODE/RMODE reference](https://www.ibm.com/docs/en/hla-and-tf/1.6.0?topic=support-addressing-mode-amode-residence-mode-rmode).

HLASM itself can produce ELF32 and ELF64 through ASMAXT2E. Therefore HLASM does
not imply the MVS ABI, and GAS does not by itself implement the Linux s390x ABI.
ANVIL currently supplies only HLASM with its MVS-oriented arena convention.
Linux s390x SysV, z/OS Language Environment and other linkage environments need
separate implementations. See [IBM APAR PH15557](https://www.ibm.com/support/pages/apar/PH15557).

Function and module codegen reject unsupported ABI/syntax combinations before
producing output, including empty modules and declarations. Public low-level
`anvil_mainframe_emit_mir` uses the selected descriptor's default printer.

## Current linkage and known incompatibilities

The 32-bit entry sequence saves GPRs in a 72-byte caller-provided area. R11 holds
the stable frame base; R13 advances through storage assumed to be owned by the
caller. R1 points to an address list. The emitter marks and strips a terminal bit
on parameter addresses, including its private 64-bit list representation.

Aggregates and 64-bit integers follow `systemz_abi_ops_t`. A BYVAL argument's
list entry addresses a copy made for that call; an SRET function returns the
result address in R15. On the 31-bit targets a 64-bit integer argument takes
two consecutive list entries (high word first, the words contiguous in the
value area) and a 64-bit result returns in R15 (high) and R0 (low), the
epilogue then restoring from R1. Multiplication, division, variable shifts and
floating conversions call the libgcc-named helpers (`__MULDI3`, `__DIVDI3`,
`__ASHLDI3`, `__FLOATDIDF`, ...) in this same linkage; the run-time library must
provide them, in HFP form for HFP targets.

Unsigned division and remainder of register width divide the R0:R1 pair with
`DLR`/`DLGR` on z/Architecture (remainder in R0, quotient in R1; the logical
divides are z/Architecture instructions). S/370 and S/390 have no logical
divide: they shift the pair and subtract one bit at a time, 32 steps.

There is no storage acquisition, arena capacity check or stack-growth runtime.
The generated prologue assumes more storage than the minimum caller-provided
save area. It must not be advertised as general MVS, Metal C, LE or GCCMVS
interoperability without a matching runtime and executable ABI tests.

The previous documentation incorrectly called the current 144-byte layout
F4SA. The layouts differ:

| Field | ANVIL arena-64 offset | IBM F4SA offset |
|---|---:|---:|
| Signature | Not emitted | 4 (`F4SA`) |
| Saved R14 | 24 | 8 |
| Saved R15 | 32 | 16 |
| Saved R0 through R12 | 40 through 136 | 24 through 120 |
| Back chain | 8 | 128 |
| Forward chain | 16 | 136 |

IBM specifies saving the registers into the caller-provided area and creating
and chaining any additional area required by the callee. A correct F4SA change
must update prologue, epilogue, dynamic allocation and the runtime contract
together; renaming the existing layout would be incorrect. See [IBM: If starting in AMODE 64](https://www.ibm.com/docs/en/zos/2.5.0?topic=area-if-starting-in-amode-64).

Further open items found during source review:

- FPRs: every CALL clobbers all FPRs (the MVS linkage saves none), and the
  pools depend on the CPU model: S/370 allocates F2 with F4/F6 as spill
  scratch; BFP-capable models allocate F1-F13 with F14/F15 as scratch. z/OS
  normally treats FPR8-FPR15 as nonvolatile; language options can affect the
  contract. See [IBM AFP conventions](https://www.ibm.com/docs/en/cobol-zos/6.5.0?topic=ecco-afp).
- Emitted memory operands and shift counts never use R0 as a base register
  (base-field zero means no base; see [IBM's register-zero addressing rules](https://www.ibm.com/docs/en/hla-and-tf/1.6.0?topic=instruction-using-general-register-zero)):
  parameter addresses go through R14, or the argument's own register when
  its reader reads it in place (never R0), dynamic allocation through R1. This is
  checked by assembly substring tests only; execution tests are still missing.
- Base register: with the relative-and-immediate facility (S/390 G1 and later,
  APAR PN91458; `ANVIL_FEATURE_ZARCH_IMMREL`) R12 addresses the function's literal pool
  (`LARL R12,name#LIT` on z/Architecture; on S/390 a `BRAS` over an `AL4`
  constant), so a function may be as long as `J`/`BRC` reach (64 KB). On
  S/370 and S/370-XA a function that fits one base register keeps the
  entry-point base; a longer one bases R12 on its literal pool (`BAL
  R12,12(,R15)` over an `AL4` constant at entry) and every branch loads its
  target from the pool and branches through R15 (`BCR`). The pool itself
  must stay under 4 KB; a function whose pool would not is refused.
- Names: one deterministic mapping for every module. A lowercase name of at
  most 8 characters is uppercased, but for a register equate's (`r0`-`r15`,
  `f0`-`f15`: every module equates `R0`-`R15` and `F0`-`F15`); any other name
  keeps up to three leading
  characters, then `@` and a hash (8 characters in all, as OBJ externals
  require). `ENTRY`/`EXTRN` of a renamed symbol add `ALIAS C'source-name'`
  (continued in column 16 when it passes column 71). Internal labels use `#`
  (`NAME#B3`, `NAME#LIT`), which no mapped name contains.
- External relocations and the selected character encoding still need
  assembler and binder validation; no HLASM-compatible assembler is part of
  the test suite.
- The 64-bit terminal-bit parameter-list convention, aggregate arguments,
  register returns and cross-language calls have not been certified against a
  chosen native compiler/runtime contract.

These limitations remain visible rather than being hidden by the directory
reorganization. ISA validation should use the applicable edition of the
[z/Architecture Principles of Operation, SA22-7832-14](https://www.ibm.com/docs/en/module_1678991624569/pdf/SA22-7832-14.pdf?cp=HW11W)
and the original [System/370 Principles of Operation, GA22-7000-0](https://www.bitsavers.org/pdf/ibm/370/princOps/GA22-7000-0_370_Principles_Of_Operation_Jun70.pdf).
The latter is an IBM manual hosted in the Bitsavers archive.

## Storage operands and CPU facilities

Loads and stores address `D(X,B)`: base, optional index and a displacement.
The RX forms (`L`, `ST`, `LH`, `IC`, `LE`, `LD`, ...) take an unsigned
12-bit displacement on every model. The long-displacement facility (z990 on,
`ANVIL_FEATURE_ZARCH_LONGDISP`) gives their RXY forms (`LY`, `STY`, `LHY`,
`STHY`, `ICY`, `STCY`, `LEY`, `LDY`, `STEY`, `STDY`) and the RXY loads
(`LG`, `STG`, the extending `LGB`/`LLGC`/`LGH`/`LLGH`) a signed 20-bit one
(-524288..524287); without it those RXY loads see only the low 12 bits.
A frame slot's address (`systemz_emit_frame_address`) is `LA` within the
12-bit displacement, `LAY` within the 20-bit one of the facility (neither
touches the condition code), and otherwise the offset loaded and added to
R11 (`ALR`/`ALGR`).
`LGF`/`LLGF`, `LGH`/`LLGH` and `LLGC` are base z/Architecture instructions
(marked N, new in z/Architecture, in the instruction list of the Principles of
Operation, SA22-7832-03); `LB`/`LGB` came with the long-displacement facility
(marked LD), so a z900 sign-extends a byte with `IC` and shifts. A narrow
load that its extension alone reads loads into the extension's register
already extended, and a narrow load printed extended needs no second
extension. Stores of constants go straight to storage: `MVI`/`MVIY` a byte on
every model (`MVIY` with long displacements), `MVHHI`/`MVHI`/`MVGHI` a
sign-extended halfword with the general-instructions extension (z10; marked GE
in the instruction list of the Principles of Operation, SA22-7832-08). They
take a base and a 12-bit unsigned displacement only, so an indexed or far
address stores through R1. Compares of a load, or of its extension, with a
constant read the storage the same way (`systemz_fold_compare_immediate`):
`CLI`/`CLIY` a byte on every model, `CHHSI`/`CHSI`/`CGHSI` (a signed
halfword) and `CLHHSI`/`CLFHSI`/`CLGHSI` (an unsigned one) with the
general-instructions extension. The form compares the storage as it is: a
zero-extended value compares as unsigned in either order, a sign-extended
one as signed (no signed byte form), equality either way on the storage's
bits; the constant has to lie in the extended value's range (one rule with
x86's memory compares and the IR's narrowing, `anvil_narrow_compare_constant`,
the chain found by `anvil_mir_isel_storage_compare_reader`). A volatile
load stays a load. A load, an operation with a constant and a store back to
the same address update the storage in place (`anvil_mir_fold_memory_updates`,
`systemz_storage_update`): `NI`/`OI`/`XI` a byte on every model
(`NIY`/`OIY`/`XIY`, long-displacement facility, with long displacements), and
with the general-instructions extension `ALSI`/`ALGSI` add a signed byte to a
word or doubleword, a subtract adding the negated constant. The logical adds
are used, never `ASI`/`AGSI`: those are arithmetic and raise a fixed-point
overflow interruption when the program mask enables it, as the adds of
registers (`ALR`/`ALGR`) never do. No storage form adds a register, so a
register operand, an indexed address or a constant outside the form keeps
the load and the store. A 32-bit constant in a signed halfword loads with
`LHI` where the relative-and-immediate facility exists (S/390 on), not from the
literal pool. A load whose only reader is an operation taking a storage
operand is that operand (`anvil_mir_isel_load_operand`): `AL`, `SL`, `N`, `O`, `X`
(`ALY`... with long displacements), `ALG`, `SLG`, `NG`, `OG`, `XG`, `MSG`, and the
FP arithmetic (`ADB`/`SDB`/`MDB`/`DDB`, RXE with short displacements only; HFP
`AD`/`SD`/`MD`/`DD`); the 32-bit multiply keeps the R0:R1 pair. A compare of
a loaded word or doubleword with a register reads it from storage as well
(`C`/`CL`/`CG`/`CLG`, `CY`/`CLY`; `anvil_mir_isel_compare_reads`, the rule x86
uses): the register is the first operand, so a load on the left swaps the
condition (`anvil_mir_isel_swapped_compare`). A compare with a constant keeps its
immediate forms, and one whose carry an add or subtract reads
(`anvil_mir_isel_carry_step`) keeps its registers. On z/Architecture
`x + (a u< b) + y` and `x + (a u> b) + y` add the carry a logical compare
leaves (condition code 2, its leftmost bit, when the first
operand is the higher): `CLR`/`CLGR` then `ALCR`/`ALCGR` of y, or of R0
loaded with `LHI R0,0` (no y), new in z/Architecture (marked N3: added to
ESA/390 later); `x - (a u< b) - y` subtracts the borrow of a logical
subtract into R0 (`SLRK`/`SLGRK R0,a,b` with the distinct-operands
facility, else `LR`/`LGR R0,a` and `SLR`/`SLGR R0,b`) with `SLBR`/`SLBGR`
(`anvil_mir_isel_carry_step`). An add or subtract whose carry or borrow
the next add reads (`anvil_mir_isel_carry_chain`) prints as itself, a
logical `ALR`/`SLR` (`ALGR`, `ALRK`, `AL`... forms) whose condition code
holds the carry (a subtract's: no borrow), with no compare, then `ALCR` or
`SLBR` (`ALCGR`/`SLBGR`) of the chained operand, or of R0 loaded with
`LHI` (an immediate operand, or none); an immediate operand of the first
(`AHI`, arithmetic) starts no chain. The S/390 models (G1 to G6) predate
these instructions, so S/390 word pairs keep `CLR` and the separate add.
On z/Architecture a word zero-extended for a 64-bit add (either operand)
or subtract (its right operand) is that instruction's `ALGFR`/`SLGFR`,
with no `LLGFR` (a sign extension has only the arithmetic `AGFR`/`SGFR`,
which the printer avoids as it does `AGR`); not where the result's
register holds the word but not the other operand. A multiply by 2^k
into another register is one `SLLG` (or `SLLK` with distinct operands)
from its source. The high
half of a product (`UMULH`/`SMULH`, which division by a constant uses) goes
through the R0:R1 pair, the printer's temporaries outside the pools: `LR R1`
(`LGR`) takes one factor, `MR`/`MLR`/`MLGR R0` multiplies it by the other,
and R0, the even register, holds the high half; z14's `MGRK R0,a,b`
(miscellaneous-instruction extensions 2) gives the signed 64-bit one without
the copy. `MR` exists on every model; the logical multiplies and the 64-bit
forms on z/Architecture only, so S/370 and S/390 price the signed word alone
(`systemz_scalar.c`: one table for the 31-bit variants and one for
z/Architecture, chosen by the descriptor, read by the cost hook, the legality
check and the printer; a row's `form` tells the printer the pair form from
`MGRK`'s). Division by a constant takes the reciprocal only where it costs
less than the division (`anvil_systemz_division_cost`): z/Architecture prices
`DR`/`DLR` at 30 and `DSGR`/`DLGR` at 60 (cycles, z196 to z15), so it takes
`MR`/`MLR`/`MLGR`; the 31-bit variants price `DR` at its five instructions
(`LR`, `SRDA`, `DR`, `LR` and the divisor's load), as their `MR` row counts
instructions, and keep dividing.
Conditions are branch masks over condition codes 0 (equal), 1 (low), 2
(high) and 3 (unordered, BFP only: an HFP compare never sets it, so the
unordered predicates of an HFP compare hold exactly where their ordered
part does): a compare's mask is its outcome set (`systemz_cond_mask`), an
integer one widened with code 3 where that names a mnemonic (`BNE` 7,
`BNH` 13, `BNL` 11).  `BRC`/`BC`, `LOCGR` and `LOCGHI` (`LOCR` and
`LOCHI` on the S/390 target with a z/Architecture model) read it directly
after an
integer or FP compare (`CR`, `CDBR`, `CER`...), every select and the branch
of the block reading one compare's condition code
(`anvil_mir_isel_flag_readers`); copies, stores, general-register constants,
symbol addresses and spill accesses whose slot address needs no add (a
reload without extension; `systemz_frame_slot_direct`) keep it (`systemz_keeps_flags`, the moves by
`systemz_move_keeps_cc`), and so does an
extension printed as a copy, `LGFR` or `LLGFR`, or with the
extended-immediate facility `LLGCR`/`LLGHR`/`LGBR`/`LGHR` from the source
register (`systemz_extend_form`: not a narrow value masked with `N` or
shifted with `SLL`/`SRA`; a compare's 0 or 1 narrower than 32 bits extends
to 64 bits as a copy, as it fills the register, unless a reload left it
unextended; another value the isel facts bound within its low word is
extended to 64 bits by `LLGFR` alone); a ZEXT reader of the compare then
reads the 0/1 value the printer sets right after it (`LOCGHI` or `LOCHI`
from z13, `LOCGR` or `LOCR`, or `LA` around a branch), the selects the
condition code. A narrow reload's extension (`XR`, `N`, `SRA`; counted so
too when the extended-immediate facility extends it by `LLGHR` or `LGBR`,
which keep it) or the add of a far slot's address (`ALR`/`ALGR`) ends what
the printer knows of it.  `x & c` with `c` within one halfword of the low
word, tested against zero, is `TMLL`/`TMLH` (`ANVIL_FEATURE_ZARCH_IMMREL`,
`anvil_mir_isel_and_test`): condition code 0 when the selected bits are
zero, else 1-3. A
constant address (a GEP of constant indices) becomes base + displacement
where the CPU's forms reach it, and the displacement goes into an index
register otherwise. With the general-instructions extension (z10) a global
read or written with no index needs no `LARL`: the relative-long forms
(marked GE) `LRL`, `LGRL`, `LGFRL`, `LLGFRL`, `LHRL`, `LGHRL`, `LLHRL`,
`LLGHRL`, `STRL`, `STGRL` and `STHRL` address `SYMBOL+offset` from the
instruction (`systemz_takes_symbol`, the shared `takes_symbol` hook). They
raise a specification exception unless the address is a multiple of the
access size, so they are taken only when the global's alignment
(`anvil_global_alignment`, the `DS 0H`/`0F`/`0D` the data section aligns it
with) and the displacement make it one; bytes, FP registers, indexed and
byte-reversed accesses (`LRV`, `STRV`) keep `LARL` and the RX/RXY forms.
Every use must take the symbol so; one that does not keeps the address in a
register for all. The
lowering, the MIR address folds and the legality
verifier all read the facility from the function's CPU features
(`anvil_mir_func_cpu_features`), so no form a CPU lacks reaches the printer.

A BITCAST between a general and a floating register (an IR bitcast between
an integer and a floating type, or a frame store forwarded to a load into
the other register file, doc/BACKENDS.md) stores the source to the frame's
floating temporary (`fp_temp_offset` from R11, which the HFP conversions
also use) and loads it into the destination: `ST` and `LE` or `STE` and `L`
for a word (a short floating value is the left word of its FPR), `STG` and
`LD` or `STD` and `LG` for a doubleword on z/Architecture. A 64-bit value
on the 31-bit targets is a word pair, which the shared pair lowering moves
through a frame slot. The z9's direct moves (`LDGR`, `LGDR`) are not used:
no CPU feature names the facility yet.

## Decimal arithmetic

The decimal operations (doc/IR.md, "Decimal arithmetic") are calls of run-time
routines; where the decimal instructions take an operation's operands, the
lowering puts `ANVIL_MIR_OP_DECIMAL` in place of the call (its immediate
packs the routine and the operands' types, `backend/common/decimal_mir.h`)
and the printer (`asm/hlasm_decimal.c`) emits the instructions, which every
model from S/370 on has. The operation works in three packed fields of 16
bytes (31 digits) in a frame slot (one per function, which its decimal
operations share: they never overlap), addressed from R14; R0 gathers the result
(not R15, which a function past one base register's reach branches through).
An operand comes into a field by `ZAP` (an IBM zoned one by `PACK` first,
then `ZAP` onto itself), an unsigned one made positive (`OI` of the sign
nibble), its scale aligned by `SRP` (right with a rounding digit of 0, which
truncates). Sums and differences are `AP`/`SP` of two fields, a product `MP`
by a multiplier of 8 bytes at most, a quotient `DP` by such a divisor after
`ZAP` tested it for zero, a comparison `CP`. A result is stored by `MVC` of
its low-order bytes once `CLC` (against a zeroed field) and `TM` of an even
precision's pad nibble have set the overflow result, then `ZAP` of the
receiver onto itself (a negative zero made positive); an IBM zoned receiver
is `UNPK` of such a packed copy. To an integer: `CVBG` (z/Architecture, 18
digits) or `CVB` of the field's last 8 bytes (9 digits, the high word of the
`i64` its sign); from an integer `CVDG` (z/Architecture). The shapes are
chosen (`systemz_decimal_inline`, which the legality hook checks again) so
that no instruction overflows and no division is by zero or too large:
whatever the program mask's decimal-overflow bit, nothing interrupts. The
routine stays for ASCII zoned operands, zoned ones past 16 bytes (`PACK`'s
and `UNPK`'s reach), operands whose aligned digits leave no room in a field,
multipliers and divisors past 8 bytes, conversions past `CVB`'s 9 digits on
32-bit registers and from an integer there (a register pair). A routine the
instructions replace at every call gets no `EXTRN` (`systemz_declaration_referenced`),
so a program whose decimal operations are all instructions links without the
routines.

## Block memory operations

Copies, moves, fills and compares (doc/IR.md, "Block Memory Operations") are
performed inline on every model: the backend's `mem_lowering` hook
(`anvil_systemz_backend_mem_lowering`) answers the shared expansion whatever
routine the module registers, so an HLASM program calls none.  The expansion
uses general registers (the family has no vector unit modelled): straight
loads and stores up to 8 accesses, otherwise a loop, a compare reading words
in their big-endian order unswapped.  Not done yet (doc/REVIEW.md R216): the
storage-to-storage forms `MVC`/`XC`/`CLC` up to 256 bytes, `MVCLE`/`CLCLE`
(`ANVIL_FEATURE_ZARCH_CMPMVE`) or `MVCL`/`CLCL` on S/370 above, and `EXRL`
(`ANVIL_FEATURE_ZARCH_EXECUTE_EXT`) or `EX` for short lengths known at run
time.

## Validation boundary

`tests/mainframe_mir_lowering_regression.c` exercises source lowering, variant
legality, spilling and HLASM output. `tests/backend_dispatch_regression.c`
exercises all seven PPC/SystemZ targets through registered backend callbacks,
including unsupported configurations, declarations and empty modules.

These tests run on Windows and Linux hosts. They do not assemble with IBM HLASM
or execute under MVS/z/OS. QEMU's Linux s390x user mode cannot validate MVS
linkage or a GOFF load module. Native readiness requires a selected OS/runtime,
the matching assembler and binder, and bidirectional call tests covering
register preservation, argument lists, frame storage and floating point.
