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
    systemz_isa.c            Operations every variant prices by CPU feature: scalar (MR, LPR; LPGR, RLL, RLLG, MLR, MLGR, MGRK on z/Architecture; BFP multiply-add and square root) and vector
    systemz_codegen.c        Configuration validation and pipeline orchestration
    targets/
        s370.c              S/370 identity, capabilities and policy binding
        s370_xa.c           S/370-XA identity, capabilities and policy binding
        s390.c              S/390 identity, capabilities and policy binding
        zarch.c             z/Architecture identity, capabilities and policy binding (MVS and Linux)
    abi/
        mvs_arena_31.c       ANVIL 32-bit save-area prologue and epilogue
        mvs_arena_64.c       ANVIL 64-bit save-area prologue and epilogue
        mvs_os.c             The OS linkage of MVS and z/OS: argument lists, save areas, frames at the next available byte
        elf64.c              Linux s390x ELF ABI: arguments, frames, prologue and epilogue, va_list
    asm/
        hlasm.c             Allocated MIR instructions, the function's printing passes, the HLASM and Assembler XF syntaxes
        statement.c         Statements in a syntax: instructions and their lengths, labels, branches, the literal table
        vector.c            The vector facility's operations (MIR VECTOR instructions)
        atomic.c            Atomic operations (MIR ATOMIC instructions): CS, CSG, the interlocked-access forms
        hlasm_data.c        Global storage and initializer encoding
        hlasm_names.c       Symbol spelling (HLASM's and Assembler XF's), ENTRY and EXTRN
        hlasm_dispatch.c    HLASM and Assembler XF printer vtables and module terminator
        gas.c               The GNU assembler syntax, ELF data
```

`systemz_abi_ops_t` is a linkage: how arguments, results and frames travel in
the lowering (`lower_params`, `lower_call`, `lower_return`, `lower_va_start`)
and in the printer (`prepare_frame`, the prologue and epilogue, incoming and
outgoing stack arguments, calls, dynamic allocation, `va_start`), its call
clobbers and its `va_arg`. `systemz_asm_ops_t` selects the function's syntax
(`spelling`, a `systemz_syntax_t`), data printing, module framing and symbol
spelling. Descriptors bind one of each: S/370,
S/370-XA, S/390 and z/Architecture's default bind the MVS arena linkage
(`SYSTEMZ_MVS_LINKAGE`) to HLASM (S/370 to Assembler XF's subset of it,
`systemz_xf_ops`: "Assembler XF" below); under `ANVIL_ABI_MVS_OS` the four
bind the OS linkage of MVS and z/OS (`systemz_mvs_os_31_abi_ops`,
`systemz_mvs_os_64_abi_ops`; the `*_os_target_desc` descriptors, variants
`ANVIL_MAINFRAME_VARIANT_S370_OS` to `ZARCH_OS`) to the same printers;
z/Architecture under `ANVIL_ABI_SYSV` binds the Linux s390x ELF linkage to
the GNU assembler (`zarch_linux_target_desc`,
`ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX`). The
backend picks the descriptor from the context's ABI (`systemz_backend_desc`),
and `anvil_backend_ops_t.abi_syntax` tells `anvil_ctx_set_syntax` which syntax
an ABI prints.

Instruction-width decisions use descriptor capabilities. Architecture and host
selection do not use conditional compilation in these components. No component
includes another component's `.c` file.

## Implemented target profiles

These are ANVIL's current profiles, not a claim that every historical processor
in each family implements all of the profile's facilities.

| Target | Pointer storage | Address bits | GPR width | FPR profile | Default FP | AMODE / RMODE |
|---|---:|---:|---:|---|---|---|
| S/370 | 4 bytes | 24 | 32 | F0, F2, F4, F6 | HFP | none (Assembler XF has neither) |
| S/370-XA | 4 bytes | 31 | 32 | F0, F2, F4, F6 | HFP | 31 / ANY |
| S/390 | 4 bytes | 31 | 32 | 16 registers | HFP | 31 / ANY |
| z/Architecture | 8 bytes | 64 | 64 | 16 registers | HFP / IEEE | 64 / ANY |
| z/Architecture, Linux (`ANVIL_ABI_SYSV`) | 8 bytes | 64 | 64 | 16 registers | IEEE only | ELF |

A z/Architecture CPU model (`z900` to `z17`) also runs the S/390 target: the
code is then AMODE 31 in z/Architecture mode, with 32-bit pointers and the
model's facilities, as z/OS runs AMODE 31 programs on current machines,
but for z/Architecture's own instructions (`LARL`, `BRCL`, `RLL`, `MLR`), which
only the 64-bit target prints (`ANVIL_FEATURE_ZARCH_64BIT`, a mode feature of
the z/Architecture target).

The CPU catalogue gives each model its facilities as the Principles of
Operation (SA22-7832) lists them, checked against LLVM's
`SystemZProcessors.td` (`llvm-mc -mcpu=X`) where LLVM models them: the ESA/390
G1-G4 have the relative-and-immediate, string (`CLST`, `MVST`, `SRST`) and
compare-and-move-extended (`CLCLE`, `MVCLE`) facilities; the G5 and G6 add BFP
and the HFP extensions; the z900 z/Architecture's own instructions (ESAME, in z/Architecture mode:
`ANVIL_FEATURE_ZARCH_64BIT`);
the z990 long displacements and HFP multiply-add; the z9 extended immediates
and DFP; the z10 the general-instructions extension and `EXRL`; the z196
distinct operands, high word, interlocked access 1, fast-BCR-serialization,
load/store on condition, population count and the floating-point extension; the zEC12 miscellaneous
extensions, interlocked access 2 and DFP zoned conversion; the z13 the vector
facility, load/store on condition 2, DFP packed conversion and
load-and-zero-rightmost-byte; the z14 vector enhancements 1, vector packed
decimal and miscellaneous extensions 2; the z15 vector enhancements 2, the
packed-decimal enhancement and miscellaneous extensions 3; the z16 NNPA and
packed-decimal enhancement 2; the z17 (arch15) vector enhancements 3,
packed-decimal enhancement 3 and miscellaneous extensions 4. GCC's level names
(`arch5` for the z900 to `arch15` for the z17) and `zEC12` name the same
models.

All five have real lowering, legality checking, allocation, spilling and text
emission. The Linux form runs under qemu-user and the S/370 form under MVS 3.8
on Hercules (see "Validation boundary"); the S/370-XA, S/390 and
z/Architecture HLASM forms, which MVS 3.8 cannot run, are checked by unit
tests and by reading their output. Atomics are `CS`/`CSG` and the
interlocked-access forms where the model has them (BACKENDS.md, "Atomics";
doublewords on the 31-bit forms are refused); variadic functions read their
arguments through the MVS parameter list or the Linux `va_list`. CPU model/facility gating
still needs a systematic audit.

## Architecture, linkage and assembler are separate contracts

The ISA does not prescribe an upward-growing C stack, R1 parameter lists or
HLASM syntax. Those choices belong to an execution environment and its tools.
The `ANVIL_STACK_UP` metadata describes ANVIL's current arena convention.

IBM defines AMODE as addressing mode and RMODE as residence mode. In particular,
`RMODE ANY` means 31-bit residence, even alongside `AMODE 64`; it does not mean
unrestricted 64-bit residence. See the [HLASM AMODE/RMODE reference](https://www.ibm.com/docs/en/hla-and-tf/1.6.0?topic=support-addressing-mode-amode-residence-mode-rmode).

HLASM itself can produce ELF32 and ELF64 through ASMAXT2E. Therefore HLASM does
not imply the MVS ABI, and GAS does not by itself implement the Linux s390x ABI.
ANVIL supplies HLASM with its MVS-oriented arena convention or the OS linkage
of MVS and z/OS (below), and the GNU assembler with the Linux s390x ELF ABI
(below). XPLINK is not supported; z/OS Language Environment's own stack
management (its NAB checks and extension) needs a run-time of its own. See
[IBM APAR PH15557](https://www.ibm.com/support/pages/apar/PH15557).

Function and module codegen reject unsupported ABI/syntax combinations before
producing output, including empty modules and declarations. Public low-level
`anvil_mainframe_emit_mir` uses the selected descriptor's default printer.

## Linux s390x ELF ABI

`abi/elf64.c` implements the zSeries ELF ABI supplement as clang and GCC
use it. Integer and pointer arguments go in R2-R6, extended to 64 bits by the
caller; `float` and `double` in F0, F2, F4, F6; the rest in doublewords from
160 bytes above the caller's stack pointer, a narrower value at the end of its
doubleword (an integer extended, so it fills it). An aggregate of 1, 2, 4 or 8
bytes travels as an integer of its size, or in an FPR when it is a struct of
one `float` or `double` (nested structs of one member unwrap, arrays and
unions do not; trailing padding is allowed, so an 8-byte struct of one
`float` goes as a value of 8 bytes, the float in the register's left half:
clang's and GCC's rule, `elf_single_element`); any other is passed by
reference to a copy the caller makes. Results return in R2 (an integer
extended to 64 bits by the callee) or F0; an aggregate through the hidden
pointer the caller passes first, which the callee does not return. R6-R15 and
F8-F15 are preserved: calls clobber R0-R5, R14 and F0-F7
(`call_gpr_clobbers`, `call_fpr_clobbers`), so the allocator keeps values
across calls in R6-R11, R13 and F8-F15 (R11 not in a function with a dynamic
allocation). Of the vector registers (z13 on) a call keeps only the leftmost
doublewords of V8-V15, which are F8-F15 (`call_vector_partial`); V0-V7 and
V16-V31 it clobbers (`call_vector_clobbers`), so no vector survives a call
in a register, and a function writing V8-V13 saves the FPRs they hold
(below). Vectors travel in no argument or result: the lowering refuses one
(clang passes them in V24-V31).

The frame, from the stack pointer up: the 160-byte register save area and the
outgoing arguments (only when the function calls), the frame slots and
spills, the saved FPRs. R15 bases it, or R11 when dynamic allocation moves R15
(the linkage's `dynamic_frame_reg`, `emit->frame_reg`). The prologue
saves, by `STMG` into the caller's save area at 8 * n: the allocated
registers of R6-R15, R11 under a dynamic allocation, R15 when there is a frame
or a dynamic allocation, R14 when a call returns to the function (a sibling
call alone needs no return address), R2-R6 in a variadic
function (`elf_prepare_frame`), and what the printed code itself wrote of
R6-R14 (fixed temporaries are named through `systemz_temp`, which records
them in `emit->clobbered_gprs`) and R12 when it read a literal
(`elf_settle`). Since the prologue is printed before the code, the function
is printed again when a pass found more to save (`systemz_emit_mir`, at most
`SYSTEMZ_MAX_PASSES`); each pass only adds, so it settles. After `STMG` come
`AGHI R15,-size` (past 32767 bytes the size in R0, `LGFI` with extended
immediates or else a literal after `LARL R12`), `LGR R11,R15` and the FPR
stores, each step with its call-frame record as clang prints them
(`.cfi_startproc`; `.cfi_offset %rN, 8 * N - 160` for each saved GPR,
`.cfi_def_cfa_offset 160 + size` after the allocation,
`.cfi_def_cfa_register %r11` for a frame pointer, `.cfi_offset %fN` for each
saved FPR; `.cfi_endproc` after `.size`); like clang by default, no back chain
is stored. Each `RET` is the FPR loads, `LMG` from the save area and `BR
R14`; an offset beyond the CPU's displacements is based on R14, which the
`LMG` reloads, so R1 survives for a sibling call's target. A leaf
function without a frame saves nothing it does not touch. A
variadic function stores R2-R6 and F0/F2/F4/F6 in the caller's save area;
`va_list` is `{ long __gpr, __fpr; void *__overflow_arg_area,
*__reg_save_area; }`, which `va_start` fills (`ANVIL_MIR_OP_VA_START`) and
`va_arg` reads in IR (a register slot while the class has registers, else
the next overflow doubleword: `anvil_va_save_area_next`, shared with
PowerPC 32); `va_copy` copies the four fields (`anvil_va_state_copy`,
shared with x86-64, ARM64 and PowerPC 32).

Both assemblers' text comes from the same statements: the printer prints
every instruction through `systemz_op` and friends (`asm/statement.c`), and a
`systemz_syntax_t` spells them. HLASM (`systemz_hlasm_syntax`, `asm/hlasm.c`)
writes columns, `R<n>`/`F<n>`, `D(,B)`, local labels `NAME#...` placed by
`DS 0H`, literals `=F'1'`/`=X'..'`/`=A(sym)` that HLASM pools at `LTORG`,
and `USING` for the base. GNU as (`systemz_gas_syntax`, `asm/gas.c`) writes
lowercase mnemonics, `%r<n>`/`%f<n>`, `D(B)`, local labels `.L<length><name>.`
(the ELF format's prefix and the function's name length first, so no two
functions' labels meet) and, for each literal, an entry of the pool it prints
after the function (`<prefix>LIT`, from a doubleword), which `LARL R12`
addresses. A literal is recorded once per function (`systemz_literal`: kind,
size, value, symbol) and both pools group the literals by size, doublewords
first, as `LTORG` does, so one size (`systemz_literal_pool_bytes`) and one
code length (each instruction's by its format, `systemz_instruction_bytes`,
checked against GNU as 2.47's encoding of the s390x kernels) decide whether
the pool is within its base's reach and the branches within theirs.
Immediates are decimal, which both assemblers read. Symbols keep their
source spelling (quoted when they would read as a register). Data uses the
shared ELF emitter (`anvil_gnu_emit_globals`) with every object and string
literal 2-aligned: `LARL` addresses halfwords; a function's string literals
go to `.rodata.str1.2` (`anvil_gnu_emit_mir_strings`), the section the ELF
format names by the alignment.
With debug files in the module (`mcc -g`), GNU as gets the DWARF 5 line
table through the shared hooks (doc/BACKENDS.md, "Debug Information"): `.file`
at the module's start, `.loc` rows before the instructions; a directive counts
no bytes in the branches' reach. HLASM prints none (doc/REVIEW.md R142).
Calls are `BRASL R14,symbol` or `BASR R14,Rn`; the code is position-dependent
(no `@PLT` or GOT forms). A sibling call (doc/BACKENDS.md, "Sibling Calls")
restores the registers and the frame, then jumps: `JG symbol`, or `BR R1`
for a target in a register; a call passing an argument in R6, which the
epilogue reloads, keeps its call. An odd address `LARL` cannot reach is the
even one and `LA` of the byte. Nothing is based in R15, the stack pointer, so the
linkage needs the immediate-and-relative facility of every CPU model
(`required_features`; a model without it is refused); a stack argument or
an allocation's address past the CPU's displacements is indexed by R1. The stack keeps 8-byte alignment: a frame
with a slot aligned to more realigns (R13 keeps the entry's stack pointer, `NILL` rounds R15 down; doc/BACKENDS.md,
"Frame Realignment"), up to a page. Limits: a symbol longer than `SYSTEMZ_SYMBOL_CAP` (512
bytes, quotes included) is refused rather than cut. qemu-user executes neither HFP instructions nor the
packed-decimal arithmetic (`AP`, `ZAP`, `CP`), so the decimal kernel and
tests that use those instructions cannot run there.

## The OS linkage of MVS and z/OS

`ANVIL_ABI_MVS_OS` (`abi/mvs_os.c`) is the standard linkage of MVS and z/OS
as the C compilers of MVS without Language Environment use it (GCCMVS with
PDPCLIB, JCC, and Metal C for integer and pointer arguments and results in
AMODE 64; the partner table below lists where each differs) and as COBOL,
PL/I and assembler programs call through it. Its calling convention is
`ANVIL_CC_MVS_OS` (the default of the ABI), the list holding the arguments'
values, and `ANVIL_CC_MVS_OS_REF`, the list holding addresses (a function type may name either). In an address
list a pointer argument is its own entry, so the storage it addresses passes
by reference (COBOL's `BY REFERENCE`: the callee's stores reach the
caller); another argument's entry is the address of a copy the caller makes
for the call (`BY CONTENT`). A front end passes a pointer by content
through the address of a copy of it.

| Rule | S/370, S/370-XA, S/390 (AMODE 24 and 31) | z/Architecture (AMODE 64) |
|---|---|---|
| Registers at the call | R13 the caller's save area, R14 the return address, R15 the entry point, R1 the argument list; R0 an aggregate result's address | the same, 64-bit |
| Kept by the callee | R0 to R14 but for the result registers (callers keep nothing in R0, R1, R14 and R15 across a call); F8 to F15 where the model has 16 FPRs | the same |
| Caller's save area | 72 bytes: back chain at 4, forward chain at 8, R14 at 12, R15 at 16, R0 to R12 from 20 | F4SA, 144 bytes: `C'F4SA'` at 4, R14 at 8, R15 at 16, R0 to R12 from 24, back chain at 128, forward chain at 136 |
| The callee's frame | at the next available byte (NAB) the caller keeps at 76 of its frame; the callee stores the back and forward chains and its own NAB (frame + frame size) at 76 of its frame | at the NAB in the caller's F4SA forward-chain word (136); the callee marks its area F4SA, chains it back (128) and keeps its own NAB at its 136 |
| Value list (`ANVIL_CC_MVS_OS`) | 4-byte words: an integer widened to a word, a 64-bit integer in two (high first), a double in 8 bytes at a word boundary, an aggregate by value in place: one narrower than a word at the word's end, a larger one from a word's start over as many words as it fills (its tail in the widest pieces that fit); no high-order bit | 8-byte slots: an integer widened to 64 bits, a word right-justified in its slot, an aggregate as on the 31-bit forms with 8-byte slots |
| Address list (`ANVIL_CC_MVS_OS_REF`) | a pointer argument itself, another argument's copy's address; the last entry's high-order bit set, which the callee clears before use | 8-byte addresses, no high-order bit |
| Results | R15 (an integer, a pointer; an integer narrower than a word extended to it, signed or unsigned as its type, and zero from a function with no result, so R15 is a return code its caller may test); a 64-bit integer in R15 (high) and R0 (low); F0 (float, double); an aggregate at the address the caller passed in R0, which the callee returns in R15 | R15, an integer extended to 64 bits; F0; an aggregate as on the 31-bit forms |
| Variadic functions | the unnamed arguments follow in the value list; `va_list` is a pointer into it, advanced by each argument's slot | the same, 8-byte slots |
| Dynamic allocation | at the frame's NAB, which then moves past it (so a later call's frame lies beyond it) | the same |
| A frame slot aligned beyond 8 bytes (up to a page) | the frame starts at the caller's NAB rounded up to the slot's alignment (`LA` and a shift pair), R13 bases all of it, so no register leaves the allocation pool; the caller's forward chain names the rounded frame | the same by `LA` and `NILL`; the caller's forward-chain doubleword stays its NAB, below the rounded frame, whose back chain names the caller's area |
| Atomics | `CS` and the interlocked-access forms where the model has them, as under the arena (BACKENDS.md, "Atomics"); a doubleword is refused | `CS`, `CSG` and the interlocked-access forms |

Floating point follows the CPU model (HFP on S/370 and S/370-XA, HFP or BFP on
S/390 G5 and z/Architecture). An HFP constant, in an instruction's literal or
in data, takes the value rounded to HFP (`anvil_fp_hfp_bits`); one HFP cannot
hold (an infinity, a NaN, a magnitude above about 7.2e75) is the largest
magnitude of its sign, and one below the smallest, about 5.4e-79, is zero: one
rule in core (`anvil_fp_format_bits`, for HFP `anvil_fp_hfp_constant_bits`)
for the shared lowering, the printers and `anvil_ctx_encode_float`. A front end diagnoses such a constant through
`anvil_ctx_float_fits` (MCC warns, as clang and GCC do for a constant past
IEEE's range; cobcy warns for a COMP-1 or COMP-2 value, which its 18-digit
literals keep within HFP's range). The shared lowering makes a constant's MIR
immediate the image in the target's format (`anvil_fp_format_bits`), which the
printer loads as it is. An f32 constant made with `anvil_const_float_rounded`
is the source value rounded once to HFP short, with its whole range (1e40, a
float above binary32's 3.4e38); MCC makes its floating literals and
initializers so, and its `float.h` and `math.h` state HFP's limits on s370,
s370_xa and s390 (`includes/targets/hfp`: radix 16, 6 and 14 hexadecimal
digits, exponents -64 to 63, `HUGE_VAL` the largest double, no infinity). An
IR constant is a double, so an HFP long constant (up to 56 significant bits)
is the double nearest the source's value, and `DBL_MAX` the largest double
HFP long holds (R458). A
64-bit multiplication is inline; 64-bit division, variable shifts and
conversions call the libgcc-named helpers as under the arena, so their
run-time library must supply them in this linkage (PDPCLIB has none: GCCMVS
compiles no `long long`). Block memory operations are performed inline, as
under the arena ("Block memory operations"), so the linkage's code calls no C
library routine of its own accord. A definition under `ANVIL_CC_MVS_OS_REF`
cannot be variadic (its list holds no type to walk by), and neither list takes
a vector argument or result (the error names the linkage).

The contract, from these sources:

- z/OS MVS Assembler Services Guide, linkage conventions (the 72-byte save
  area, the F4SA and F5SA, the parameter list's high-order bit in AMODE 24
  and 31 and its absence in AMODE 64):
  [save areas](https://www.ibm.com/docs/en/zos/2.5.0?topic=area-if-starting-in-amode-64),
  [the guide, z/OS 3.1](https://www.ibm.com/docs/en/SSLTBW_3.1.0/com.ibm.zos.v3r1.ieaa600/).
- [Metal C and MVS linkage conventions](https://www.ibm.com/docs/en/SSLTBW_3.1.0/com.ibm.zos.v3r1.ccrug00/mvslnkcnv.htm):
  value lists, 64-bit results in R15 and R0 in AMODE 31, the F4SA in AMODE
  64 with its NAB in the forward-chain word.
- GCCMVS 3.2.3 (`config/i370`, the PDPCLIB target) and PDPCLIB's
  `pdpprlg.mac`, `pdpepil.mac` and `mvsstart.asm`
  ([PDOS](https://git.code.sf.net/p/pdos/gitcode),
  [GCCMVS](https://sourceforge.net/projects/gccmvs/files/GCCMVS/GCC%203.2.3%20MVS%209.0/)):
  the NAB at 76, value lists without the high-order bit, results in R15 and
  F0, an aggregate result's address in R0, `@@CRT0` obtaining the stack.
- [JCC](https://github.com/mvslovers/jcc): value lists, 64-bit results in
  R15 and R0.
- [Language Environment's DSA](https://www.ibm.com/docs/SSLTBW_2.2.0/com.ibm.zos.v2r2.ceev100/alcudsa.htm):
  the NAB at X'4C' (76).
- The CALL macro's `VL` and COBOL's BY REFERENCE lists
  ([CALL](https://www.ibm.com/support/knowledgecenter/en/SSB27H_6.2.0/fa2mr_call.html),
  [Language Environment](https://www.ibm.com/support/knowledgecenter/SSLTBW_2.2.0/com.ibm.zos.v2r2.ceea400/sdtpt.htm)):
  address lists, the last address flagged.

Each partner differs from the others somewhere, and ANVIL follows one rule
per point:

| Partner | Agrees | Differs |
|---|---|---|
| GCCMVS and PDPCLIB | NAB at 76, value lists, R15, F0, aggregate result through R0 | GCCMVS returns a 64-bit integer in memory (it compiles none on MVS); its names are truncated to 8 characters (below) |
| JCC | value lists, R15, R15 and R0 | JCC keeps no NAB at 76 (its stack is its own): its frames do not chain with ANVIL's |
| Metal C, AMODE 64 | F4SA, NAB at 136, 8-byte value slots, integer and pointer results in R15 | Metal C returns non-integral results (float, double, aggregates) in a buffer whose address is the first parameter, ANVIL in F0 or at the address R0 carries |
| Metal C, AMODE 31 | value lists, integer and pointer results in R15 and R0 | Metal C keeps the NAB at 8 (the forward-chain word), ANVIL and GCCMVS at 76, so their frames do not chain; it returns non-integral results (float, double, aggregates) in a buffer whose address is the first parameter, ANVIL in F0 or at the address R0 carries; it flags the last entry of a variadic call's list when that entry is a pointer |
| LE non-XPLINK | NAB at 76 | LE's prologue checks the NAB against its stack's end and extends it (through the CAA in R12), which ANVIL's does not |
| COBOL, PL/I, assembler (CALL ...,VL) | address lists with the flagged last entry (`ANVIL_CC_MVS_OS_REF`) | such a caller provides a 72-byte save area and no NAB: ANVIL code entered from one needs a run-time to have set up its stack |

The F5SA (an AMODE 31 caller whose callee changes the high halves) and the
F7SA (AR mode) are not used: the 31-bit forms keep 32-bit registers, and no
form uses access registers.

Neither linkage sets up a stack: the code assumes its caller's frame holds a
NAB with room beyond it. Under MVS 3.8 PDPCLIB's start-up (`@@CRT0`, which a
C `main` reaches) obtains 256 KiB and calls `MAIN` with it. Programs entered
straight from the system (`EXEC PGM=`, whose save area has no NAB) need such
a routine.

The arena stays the default ABI: it is the linkage every existing output
uses, and changing the default would change every HLASM target's output.
The OS linkage is the one that interoperates (MVS 3.8 runs it with GCCMVS's
code and PDPCLIB, "Validation boundary"); a front end that targets MVS or
z/OS programs selects it.

## Assembler XF (S/370)

The S/370 target prints for Assembler XF (IFOX00, MVS 3.8's and VM/370's
assembler; GC33-4010, "OS/VS-DOS/VSE-VM/370 Assembler Language"), whose
language is a subset of HLASM's: `systemz_xf_ops` keeps the HLASM printer
and changes these facts (`systemz_xf_syntax`, `hlasm_names.c`):

- Symbols have at most 8 characters of `A` to `Z`, `0` to `9`, `$`, `#` and
  `@`. A source name spells as GCCMVS spells it under either linkage (the
  OS linkage's spelling, "Names", below): `_` written `@` and `$` marking a
  renamed name, so a plain name, which holds no `$`, never spells as a
  renamed one (`many_pairs` is `MAN$SMUI`, `man_smui` `MAN@SMUI`), and
  local labels start with `#`. There is no `ALIAS`, so a
  renamed symbol's `ENTRY` or `EXTRN` carries the source name as a remark.
  Two renamed symbols can still meet when their hashes do in the characters
  left after the prefix: the module's section, functions and globals, the
  linkage's run-time helper names and the decimal routines' (which calls
  reach with no declaration) are checked (`systemz_xf_names_distinct`, an
  error naming both), and two modules
  meeting so are not (the linkage editor binds the names alike), as under
  HLASM.
- Local labels are numbered: `#`, three base-36 digits of the function's
  ordinal in the module and four of the label's, each followed by its HLASM
  text as a remark (`systemz_local_label`, `short_local_labels`).
- No `AMODE` or `RMODE` statements (the descriptor's `amode` and `rmode` are
  `NULL`).
- An `F` literal lies in the signed range (`=F'-2147483648'`, where HLASM
  takes the unsigned spelling too: `xf_literal_operand`).
- The rounding of a long value to short is spelled `LRER` (HLASM also knows
  it as `LEDR`: `xf_instruction`).

An SI operand is `D(B)` on every form (`TM`): HLASM also takes no index there.
Assembler XF limits a module to 399 external symbols (`ENTRY` and `EXTRN`
included), which ANVIL does not check.

Under the OS linkage on every form, and on S/370 under either linkage, a
name of at most 8 characters spells as GCCMVS's ("Names", below). GCCMVS
truncates a longer name to 8 characters, where ANVIL keeps its hashed
spelling (a truncation would make two names of a module alike, such as
`kfactors16` and `kfactors32`): a name the two compilers share must have at
most 8 characters.

## The arena linkage and known incompatibilities

The arena linkage saves no FP register, so every call clobbers all of them and
all the vector registers (`SYSTEMZ_MVS_LINKAGE`). z/OS XPLINK-64 keeps F8-F15
and V16-V23 whole (clang saves them with `STD` and `VST`), and ANVIL's pool
takes V16 first: arena-linkage code called from XPLINK code would clobber
registers its caller keeps, so the two conventions do not interoperate
(neither do their GPR conventions).

The 32-bit entry sequence saves GPRs in a 72-byte caller-provided area. R11 holds
the stable frame base; R13 advances through storage assumed to be owned by the
caller. R1 points to an address list. The emitter marks and strips a terminal bit
on parameter addresses, including its private 64-bit list representation. An
entry past the load's displacement is indexed by R14
(`systemz_emit_parameter_address`): `L` reaches 4 KB on every model, `LG` 4 KB
as well without the long-displacement facility (the z900) and 512 KB with it.

Aggregates and 64-bit integers follow `systemz_abi_ops_t`. A BYVAL argument's
list entry addresses a copy made for that call; an SRET function returns the
result address in R15. On the 31-bit targets a 64-bit integer argument takes
two consecutive list entries (high word first, the words contiguous in the
value area) and a 64-bit result returns in R15 (high) and R0 (low), the
epilogue then restoring from R1. A 64-bit multiplication is inline (`MR` and
its corrected high word); division, variable shifts and floating conversions
call the libgcc-named helpers (`__DIVDI3`, `__ASHLDI3`, `__FLOATDIDF`, ...) in
this same linkage; the run-time library must
provide them, in HFP form for HFP targets.

Unsigned division and remainder of register width divide the R0:R1 pair with
`DLR`/`DLGR` on z/Architecture (remainder in R0, quotient in R1; the logical
divides are z/Architecture instructions). S/370 and S/390 have no logical
divide: they shift the pair and subtract one bit at a time, 32 steps.

There is no storage acquisition, arena capacity check or stack-growth runtime.
The generated prologue assumes more storage than the minimum caller-provided
save area, and the save area R13 names at entry on the arena's 8-byte alignment
(`stack_alignment`): a frame that realigns rounds R11 up from it and covers at
most the alignment less 8 bytes beyond the frame. It must not be advertised as
general MVS, Metal C, LE or GCCMVS interoperability without a matching runtime
and executable ABI tests.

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

- FPRs: under the arena every CALL clobbers all FPRs (the arena saves none; the OS linkage keeps F8 to F15), and the
  pools depend on the CPU model: S/370 allocates F2 with F4/F6 as spill
  scratch; BFP-capable models allocate F1-F13 with F14/F15 as scratch. z/OS
  normally treats FPR8-FPR15 as nonvolatile; language options can affect the
  contract. See [IBM AFP conventions](https://www.ibm.com/docs/en/cobol-zos/6.5.0?topic=ecco-afp).
- Emitted memory operands and shift counts never use R0 as a base register
  (base-field zero means no base; see [IBM's register-zero addressing rules](https://www.ibm.com/docs/en/hla-and-tf/1.6.0?topic=instruction-using-general-register-zero)):
  parameter addresses go through R14, or the argument's own register when
  its reader reads it in place (never R0), dynamic allocation through R1. The
  S/370 form runs under MVS 3.8 (`tests/run_tk5.py`, "Validation boundary");
  the other forms are checked by assembly substring tests only.
- Base register: with the relative-and-immediate facility (S/390 G1 and later,
  APAR PN91458; `ANVIL_FEATURE_ZARCH_IMMREL`) R12 addresses the function's literal pool
  (`LARL R12,name#LIT` on z/Architecture; on S/390 a `BRAS` over an `AL4`
  constant), so branches are relative (`J`/`BRC`, compare and branch) up to
  their 64 KB. On S/370 and S/370-XA a function that fits one base register
  keeps the entry-point base; a longer one bases R12 on its literal pool
  (`BAL R12,n(,R15)` over an `AL4` constant at entry) and every branch loads
  its target from the pool and branches through R15 (`BCR`; a counted loop
  `BCTR` through it), the function printed again with these far branches
  (`emit->far_branches`, decided from the printed length). Relative branches
  to blocks are relaxed one by one through the shared `anvil_branch_reach`
  (src/backend/common/branch_reach.h), the printer counting each instruction's
  bytes: a branch whose block lies past its 65534 bytes takes its far form
  alone. On z/Architecture that is `BRCL` (4 GB; ESAME, the z/Architecture
  facility; HLASM's extended mnemonics `JL<cond>` and `JLU`, GNU as's
  `jg<cond>` and `jg`: HLASM's `JLE` is GNU as's `jge`), a compare and branch
  becoming its compare (`CR`, `CHI`, `CLFI`...) before it and a counted loop's
  step an add of -1 (`AHI`/`AGHI`, or under the MVS linkage `SLFI`/`SLGFI`
  of 1 or `LHI R0,-1` and `ALR`: "The program mask" below); on S/390 (a
  31-bit target, whatever its CPU) the
  based form through R15 (a counted loop's `BCTR` through it), its address
  constant joining the pool only when the form replaces the near one. The pool
  itself must stay within its base's 4 KB; a function whose pool would not is
  refused with an error naming the pool.
- Names: one deterministic mapping for every module. A lowercase name of at
  most 8 characters is uppercased, but for a register equate's (`r0` to
  `r15`, `f0` to `f15`, `v0` to `v31`: every module equates `R0` to `R15`,
  `F0` to `F15` and `V0` to `V31`); any other name
  keeps up to three leading
  characters, then `@` and a hash (8 characters in all, as OBJ externals
  require). `ENTRY`/`EXTRN` of a renamed symbol add `ALIAS C'source-name'`
  (continued in column 16 when it passes column 71; Assembler XF: above),
  except for a name a `C''` constant cannot spell: one holding a quote, an
  ampersand or a UTF-8 character of U+0080 and above (an extended identifier,
  which no EBCDIC code page holds), linked by its HLASM name alone, between
  ANVIL's modules, and printed nowhere else in the source (the characters it
  keeps skip the bytes of such characters: `f\303\251e` keeps `FE`).
  That is the arena's spelling. The OS linkage's descriptor states that its
  names spell as GCCMVS, PDPCLIB and Metal C (NOLONGNAME) spell them, on
  every form (`gccmvs_names`): `_` as `@` and `$` marking a renamed name
  (`__gtout` is `@@GTOUT`, the name PDPCLIB's stream header calls, and
  `my_var` `MY@VAR`), so the OS linkage's code links with theirs.
  Internal labels use `#`
  (`NAME#B3`, `NAME#LIT`), which no mapped name contains: the HLASM syntax's
  local prefix (`systemz_local_label`). The module's control section takes
  the module's name, or, when one of its symbols has that name too (a
  section and a label cannot share a name), the name with `.section`, which
  spells as a renamed name (`systemz_section_source`). A string constant's
  storage is labelled `#` and six hexadecimal digits (`#000000`), which no
  source name and no function's internal label spells.
- Calls: on the 31-bit forms a call loads its target from an address
  constant, `=V(NAME)` for a symbol of another module or an external
  function, `=A(NAME)` for an internal function of the module (the linkage
  editor resolves a V-type constant only against an entry point, which an
  internal function has not).
- External relocations and the character encoding: Assembler XF and the MVS
  3.8 linkage editor take the S/370 form's ("Validation boundary"); IBM
  HLASM and the z/OS binder are not part of the test suite. The strings are
  the bytes the front end gives: MCC writes them in IBM-1047 on these
  targets (its `-fexec-charset`), cobcy in ASCII (R453).
- The arena's 64-bit terminal-bit parameter-list convention, aggregate
  arguments and register returns are ANVIL's own: code that calls or is
  called by other compilers' code takes the OS linkage.

These limitations remain visible rather than being hidden by the directory
reorganization. ISA validation should use the applicable edition of the
[z/Architecture Principles of Operation, SA22-7832-14](https://www.ibm.com/docs/en/module_1678991624569/pdf/SA22-7832-14.pdf?cp=HW11W)
and the original [System/370 Principles of Operation, GA22-7000-0](https://www.bitsavers.org/pdf/ibm/370/princOps/GA22-7000-0_370_Principles_Of_Operation_Jun70.pdf).
The latter is an IBM manual hosted in the Bitsavers archive.

## The program mask

The PSW's program mask (bits 20 to 23: fixed-point overflow, decimal
overflow, HFP exponent underflow, HFP significance) decides whether the
signed arithmetic (`AR`, `AHI`, `AHIK`, `SR`, `LCR`, their G forms)
interrupts on an overflow; the logical forms (`ALR`, `ALFI`, `SLFI`,
`ALHSIK`...) never do, nor do the multiplies (`MSR`, `MHI`), which set no
condition code. An IR `add` without no-wrap flags wraps, so a form that may
interrupt is printed only where the linkage guarantees the mask off
(`overflow_masked` in `systemz_abi_ops_t`):

- Linux s390x guarantees it: the zSeries ELF ABI supplement (IBM
  `s390x-abi`, `lzsabi.tex`, version 1.7) states "The program mask pm must
  be zero before entering and before leaving a function", and the kernel
  starts a process with it zero (`start_thread` in
  `arch/s390/include/asm/processor.h` sets `PSW_USER_BITS`, which holds no
  `PSW_MASK_PM` bit). clang and GCC print `AR`, `AHI` and `LCR` for wrapping
  C adds and negations. The Linux form keeps `AHI`/`AHIK`, whose condition
  code 0 means a zero result, so a test of the sum against zero reads it;
  it negates into another register by `LCGR` from the source, and adds or
  subtracts a sign-extended word by `AGFR`/`SGFR` (see below).
- The MVS arena linkage does not: z/OS MVS Programming, Assembler Services
  Guide (SA23-1368), says only that the mask bits "are usually off" when
  MVS gives a program control, Language Environment sets them per language
  (masked for C and COBOL, fixed-point overflow on for Fortran and older
  PL/I), and an ATTACHed task's initial mask is not documented. Its adds of
  a constant are logical: `ALHSIK`/`ALGHSIK` into another register (the
  distinct-operands facility, z196), `ALFI`/`ALGFI` or `SLFI`/`SLGFI` for a
  negative constant (the extended immediates, z9; any 32-bit constant, as
  the Linux form takes `AFI`/`AGFI` beyond a halfword), else `LHI R0,c` and
  `ALR` (no literal, of which a long function or a far branch would need
  too many), but before the z9 a 64-bit add of a displacement is one
  `LA`/`LAY` and a decrement `BCTR`/`BCTGR` with R0 (no branch), neither
  setting the condition code; before the z196 a 64-bit add into another
  register is `LA`/`LAY` (below); a zero result sets their condition code 2, which no zero test
  reads, except a counted loop's far step (`SLFI`/`SLGFI` of 1, or `LHI R0,-1`
  and `ALR`), which branches on it. A negation is the complement (`X`/`XG`
  of a literal of ones) plus one (`ALFI`, or `AL` of a literal), then
  `LTR`, which leaves `LCR`'s condition code for a zero test of the result;
  the HFP conversions negate the same way. An integer absolute value is not
  `LPR`/`LPGR` (which the Linux form prints) but `(x ^ s) - s`, s the sign
  by `SRA`/`SRAG`, subtracted by `SLR`/`SLGR`: the cost hook prices no
  scalar integer ABS for this linkage (`systemz_elf_regression`
  `test_wrapping_arithmetic_never_interrupts`). The register adds and subtracts
  are `ALR`/`SLR` and their forms in both linkages, and the bit-by-bit
  unsigned division of the 31-bit targets subtracts with `SLR`.

No decimal instruction ANVIL prints overflows (see "Decimal arithmetic"),
so the decimal-overflow bit needs no promise. The HFP bits do: an HFP add
whose fraction is zero, or a result below the smallest exponent, interrupts
where bit 23 or 22 is one and is zero where it is not. The Linux form
computes no HFP; under the MVS linkage the HFP arithmetic assumes both bits
off (doc/REVIEW.md R271).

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
`AD`/`SD`/`MD`/`DD`); a word multiply takes no storage operand (`MS` would
serve). A compare of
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
starts no chain (`AHI`'s arithmetic condition code tells no carry, and the
logical immediate forms the MVS linkage takes are not planned as chains). The S/390 models (G1 to G6) predate
these instructions, so S/390 word pairs keep `CLR` and the separate add.
On z/Architecture a word zero-extended for a 64-bit add (either operand)
or subtract (its right operand) is that instruction's `ALGFR`/`SLGFR`,
with no `LLGFR`; a sign-extended one is `AGFR`/`SGFR`, arithmetic forms
taken only where the program mask is off (`overflow_masked`), and never
in a carry chain, whose carry they do not leave (MVS keeps `LGFR` and the
logical add); not where the result's register holds the word but not the
other operand, and the add then reads its other operand from a register
(a load is not also folded into it as `ALG`). A multiply by 2^k
into another register is one `SLLG` (or `SLLK` with distinct operands)
from its source. The high
half of a product (`UMULH`/`SMULH`, which division by a constant uses) goes
through the R0:R1 pair, the printer's temporaries outside the pools: `LR R1`
(`LGR`) takes one factor, `MR`/`MLR`/`MLGR R0` multiplies it by the other,
and R0, the even register, holds the high half; z14's `MGRK R0,a,b`
(miscellaneous-instruction extensions 2) gives the signed 64-bit one without
the copy. `MR` exists on every model; the logical multiplies and the 64-bit
forms on z/Architecture only, so S/370 and S/390 take an unsigned word's
high half from `MR` corrected by the signs, as z/Architecture before the z14
takes a signed doubleword's from `MLGR` (`systemz_isa.c`: one table gated by
CPU features, read by the cost hook, the legality check and the printer; a
row's `form` tells the printer the pair form, corrected or not, from
`MGRK`'s). Division by a constant takes the reciprocal only where it costs
less than the division (`anvil_systemz_division_cost`): z/Architecture prices
`DR`/`DLR` at 30 and `DSGR`/`DLGR` at 60 (cycles, z196 to z15), so it takes
`MR`/`MLR`/`MLGR`; the 31-bit variants price `DR` at its five instructions
(`LR`, `SRDA`, `DR`, `LR` and the divisor's load), as their `MR` row counts
instructions, and keep a signed division; an unsigned one, a 32-step loop
without a logical divide, takes the corrected `MR`.
Both z/Architecture forms run in AMODE 64, where `LA` and `LAY` compute the
whole 64-bit sum, wrapping, without touching the condition code or raising
any interrupt (`systemz_address_fills`). On a model before the
distinct-operands facility, a 64-bit add into a register other than its
operand's is one of them (`systemz_add_address`): `LA` or `LAY` of a
constant that is a displacement (`LAY` needs the long-displacement
facility, z990), `LA d,0(x,y)` of two registers, neither of them R0; not a
carry chain's add, whose carry the chain reads from `ALGR`'s condition
code. From the z196 `AGHIK`, `ALGHSIK` and `ALGRK` do it. The 32-bit adds
keep their forms, as `LA` would change the upper half that the 64-bit
models' 32-bit instructions keep; the S/370, S/370-XA and S/390 targets
take none of this, as their `LA` truncates the sum to the 24 or 31 bits of
the addressing mode. A floating negation or absolute value
names its source (`LCDBR`, `LPDBR`, the HFP `LCDR`, `LPDR` and short
forms, on every family), as the integer negation does where the program mask is off.
A bitcast between a floating register and a general one moves the image,
never converting (HFP and BFP alike): an IR bitcast, or a frame store
forwarded to a load into the other register file (doc/BACKENDS.md), is a
MIR BITCAST, which `systemz_emit_image` prints. From the z9 (the
FPR-GR-transfer facility, STFLE bit 41, `ANVIL_FEATURE_ZARCH_FPR_GR`; GCC
gates the same instructions on its z9-EC DFP level) and in z/Architecture
code it is `LGDR` or `LDGR`, a short float's image being the high word of
its register (`LGDR` then `SRLG` by 32; `SLLG` by 32 into R0, then
`LDGR`). Before the z9, and in S/390, S/370-XA and S/370 code, it is a store
and a load through the linkage's image temporary (`image_temp_offset`, set
by `prepare_frame`, which the HFP conversions also read): under MVS the
frame's floating temporary (`fp_temp_offset` from R11), under Linux a
doubleword at the end of the function's own frame, as no area of the ELF
frame is free at a fixed offset (a leaf's slots start at 0, a variadic
function's FPR arguments sit in the register save area), addressed through
R1 past a 12-bit displacement's 4 KB, on every model (`systemz_frame_operand`:
R1 from `LAY` where the long-displacement facility reaches the slot, from the
offset loaded and added otherwise; `test_far_image_slot`): `STD` then `LG`, `STG` then
`LD`, `STE` then `L`, `ST` then `LE` (a short floating value is the left
word of its FPR). A double's image on the 31- and 24-bit targets is a
register pair, through a frame object of the shared pair lowering
(doc/BACKENDS.md). `systemz_elf_regression`
`test_images_between_register_files` checks the z10 and z900 under both
linkages, the z9 under MVS, and S/390 and S/370, in both directions and both
widths; `tests/run_aggregate_abi.sh` executes both directions and widths under qemu
on s390x's default z900 and on the z10.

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
condition code. HLASM and GNU as print through one statement layer, so these rules are the same for both. A narrow reload's extension (`XR`, `N`, `SRA`; counted so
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

Other forms follow the facilities the same way. With the general-instructions
extension (z10), an integer compare that only the next branch reads is
printed by the branch as one compare and branch relative (`CRJ`/`CGRJ`,
`CLRJ`/`CLGRJ`; `CIJ`/`CGIJ` against a signed byte, `CLIJ`/`CLGIJ` against
an unsigned one), with the condition as its suffix (`CGRJNH`). A compare with
storage keeps `C`/`CL`. With the extended immediates (z9-109), a word or
doubleword load that the next printed instruction compares with zero (signed,
or for equality) for its flag readers (`anvil_mir_isel_flag_readers`) is
`LT`/`LTG`, which sets the condition code itself. z/Architecture multiplies a word in place with `MSR`; S/370 and S/390
multiply in the R0:R1 pair. A multiply's high half (`UMULH`/`SMULH`, which
`strength_reduce` forms for a division by a constant where the table prices
them) comes from that pair. `MR` serves every model. `MLR`/`MLGR` give
the unsigned halves on z/Architecture (rows gated by z/Architecture mode,
`ANVIL_FEATURE_ZARCH_64BIT`); the signed doubleword's is `MGRK` on the z14
and `MLGR` before it, less each factor where the other is negative. Every
form a model has is priced: the divides a division by a constant would
otherwise take cost about twice the longest sequence (`systemz_isa.c`,
doc/REVIEW.md R23). S/370 and S/390 correct `MR`'s signed word into the
unsigned one:
they add each factor where the other is negative (for a constant factor, the
other factor whole when the constant is negative, else nothing). With the BFP facility (S/390 G5 on) and IEEE values,
`MAEBR`/`MADBR` multiply and add into the addend's register, and
`SQEBR`/`SQDBR` take square roots. Under HFP, or without BFP, the cost hook
prices neither, so they stay a multiply and an add, and a call.

The Linux linkage allocates R13, which it keeps nothing in, and R11 after
R2-R10 (`elf_alloc_gprs`, `targets/zarch.c`). R11 leaves the pool in a
function with a dynamic allocation, where it bases the frame (the linkage's
`dynamic_frame_reg`, which `systemz_legal.c` reads). The prologue saves any
of them it uses.

A stack save and restore (`ANVIL_MIR_OP_STACK_SAVE`, `_RESTORE`) go through
the linkage's `emit_stack_extent`. Under MVS the dynamic area grows up from
R13, the next save area: the save copies R13, and the restore copies it back
and rewrites the frame's forward chain (`ST R13,8(,R11)`, `STG
R13,16(,R11)`), so a callee chains its save area at the restored address.
Under Linux they copy R15, the frame then based on R11 (a restore moves the
stack pointer as an allocation does: `anvil_mir_moves_stack_pointer`).

## Vector facility

The z13's vector facility (`ANVIL_FEATURE_ZARCH_VECTOR`) gives 32 registers of
16 bytes; V0-V15 hold F0-F15 in their leftmost doublewords. The vector rows of
`systemz_isa.c` (the same table as the scalar rows: the cost hook, the
preferred width, MIR legality and the printer read it) need that feature, so
a model before the z13 has no vector type in a register: the cost hook
answers 0, the vectorizer keeps the loop scalar, and vector IR fails to
lower. On the z13 `anvil_vector_preferred_bytes` is 16 for every lane type.
The forms (asm/vector.c), each naming its result first and leaving the
condition code alone, but for a lane mask's OR on z/Architecture, whose
`LCGR`, `OGR` and `SRAG` set it (the flags pass counts every vector
instruction as changing it):

| Operation | Form |
| --- | --- |
| load, store | `VL`, `VST` (any alignment; `D(X,B)` with a 12-bit unsigned displacement only) |
| add, subtract, negate | `VA*`, `VS*`, `VLC*` (B, H, F, G) |
| multiply, high halves | `VML*` (`VMLB`, `VMLHW`, `VMLF`; no doubleword form), `VMLH*` unsigned, `VMH*` signed (B, H, F) |
| and, or, xor, not | `VN`, `VO`, `VX`, `VNO` of the operand with itself |
| leading, trailing zeros | `VCLZ*`, `VCTZ*` |
| shifts, rotates by lanes | `VESLV*`, `VESRLV*`, `VESRAV*`, `VERLLV*` |
| shifts, rotates by one count | `VESL*`, `VESRL*`, `VESRA*`, `VERLL*`: the count is the storage operand's address, a constant displacement or a base register, modulo the lane width |
| compares | `VCEQ*`, `VCH*` signed, `VCHL*` logical, swapped for `<` and complemented by `VNO` for `!=`, `>=` and `<=` (`anvil_vector_compare_from_eq_gt`, shared with PowerPC and x86) |
| select | `VSEL` (the then lanes where the mask is one) |
| doubleword BFP | `VFADB`, `VFSDB`, `VFMDB`, `VFDDB`, `VFMADB` (a * b + c into a fourth register), `VFSQDB`, `VFLCDB`, `VFLPDB`; compares `VFCEDB`, `VFCHDB`, `VFCHEDB` planned by `anvil_mir_vector_fcmp`, two into V0 and `VO` for `one`, `VNO` for the unordered predicates, `VGBM` for the constant ones |
| word BFP (z14, `ANVIL_FEATURE_ZARCH_VECTOR_ENH1`) | the same forms with `SB` for `DB`: `VFASB`, `VFSSB`, `VFMSB`, `VFDSB`, `VFMASB`, `VFSQSB`, `VFLCSB`, `VFLPSB`, `VFCESB`, `VFCHSB`, `VFCHESB` |
| reductions | the rotations of `anvil_vector_fold_steps` (shared with x86, ARM64 and PowerPC): the vector rotated by 8 bytes (`VSLDB` of it with itself) into V0 and combined with it, V0 then rotated by 4, 2 and 1 bytes into V29 and combined, down to the lane width, so every lane holds the result: `VA*` (add), `VO`, `VN`, `VX`, `VMN*`/`VMX*` (signed min, max), `VMNL*`/`VMXL*` (logical), `VFADB`, `VFASB` (z14); a general register takes element 0 (`VLGV*`; on the S/390 target, whose linkage saves only the low words, into R0, then `LR`, which the cost hook counts), an FPR is element 0, which the last combine writes. Doubleword lanes reduce into a 64-bit register only (z/Architecture targets). The OR of a lane mask (a compare's lanes, `anvil_vector_mir_is_mask`) stops after the halves on z/Architecture: `VLGVG` of the folded doubleword into R0, then `LCGR`, `OGR` and `SRAG` by 63 make it all ones or zero |
| accumulations of narrow lanes (`ACCUM_ZEXT`/`ACCUM_SEXT`) | zero-extended into words or doublewords: `VGBM` of zero, the logical sums of their groups plus it (`VSUMB` bytes into words, `VSUMGH` halfwords into doublewords, `VSUMH` halfwords into words, `VSUMGF` words into doublewords; bytes into doublewords `VSUMB` then `VSUMGF`, the zero in V29), then `VA*` to the accumulator; sign-extended by two, and zero-extended bytes into halfwords: `VREPI*` of 1 into V29, `VMAE*` (signed) or `VMALE*` (logical) of the even lanes into V0 plus the accumulator, `VMAO*`/`VMALO*` of the odd lanes plus V0; sign-extended by four (bytes into words, halfwords into doublewords): `VME*` and `VMAO*` of the lanes with ones into V0, then `VMAE*` and `VMAO*` of V0's lanes with ones (`VREPI*` again) plus the accumulator. A sign extension by eight has no form |
| broadcast | from an FPR `VREPF`/`VREPG` of element 0 (an FPR's value is its vector register's first element); a general register's low bits `VLVG*` into element 0, then `VREP*`; a doubleword `VLVGP` of the register twice; a constant a signed halfword holds after its lane's extension `VREPI*` |

The FP lanes compute only IEEE values (`anvil_fp_format_is_ieee`): under HFP
the vectors load, store, broadcast and select doublewords and compute integer
lanes. Single-precision lanes load, store, broadcast and select on the z13 and
compute from the z14 (vector enhancements 1). The lane forms the IR has no
operation for wait on a generic recognition: lane-wise `VMN`/`VMX` (z13) and
`VFMIN`/`VFMAX` (z14) for a select of a compare of its own arms,
`VFMS`/`VFNMA` for a multiply-add of a negated addend (doc/REVIEW.md, R270).
The S/390 target on a z/Architecture CPU (`-mcpu=z13`, AMODE 31 in
z/Architecture mode) has the vector facility as well, less the rows that need
a 64-bit general register, marked `ANVIL_FEATURE_ZARCH_64BIT` and last in the table
(`systemz_isa_table`): the doubleword broadcast, the doubleword lanes' common
shift count and their reductions into a register (a doubleword lives in a word
pair there).

Vectors are their own register class (`ANVIL_MIR_REG_VECTOR`), present in a
function's allocation only when it has vectors, so code without them is
unchanged. The pool takes V16-V29 first, which share no storage, then V1-V13,
which are F1-F13: the class config declares those pairs as aliases
(`systemz_vector_fprs`, `anvil_regalloc_alias_t`), so the allocator holds a
double and a vector in one register never, and a write of V8 is a write of
F8, which the Linux prologue saves (`anvil_mir_isel_saved_registers` over the
FPRs). V0 (F0) is the printer's temporary, V14 and V15 stay out (F14 and F15
are the FPR spill scratch registers, which may have no alias), and V30 and
V31 are the vector spill scratch. A reduction of lanes narrower than a
doubleword, an accumulation by the even and odd lanes and one of bytes into
doublewords work through a second temporary, V29 from the pool, which the
instruction declares its scratch before allocation
(`systemz_vector_needs_scratch`, `anvil_mir_set_instr_scratch`), so no value
lives in it there. A lane mask's OR declares it too: the mask fact follows
the compare's definition, which a spill's reload replaces, and the printer
then folds the lanes in full. A spill slot
is 16 bytes, reached through R14 past 4095 bytes (`systemz_frame_operand`);
an access past 4095 bytes from its base takes its address in a register
first, the lowering and the MIR folds asking with the access's size
(`systemz_access_displacement_fits`; the shared lowering's
`displacement_fits` hook takes it). HLASM names the registers through
`V0`-`V31` equates the module defines; GNU as reads `%v0`-`%v31`. Every
vector instruction is 6 bytes (the `V` prefix in
`systemz_instruction_bytes`).

## Decimal arithmetic

The decimal operations (doc/IR.md, "Decimal arithmetic") are calls of run-time
routines, which the family keeps from the integer expansion of small packed
operations (its `decimal_lowering` hook answers `CALL` on every model and in
every form, HLASM and Linux s390x: the instructions take a field where it is,
and raise the data exception an invalid digit or sign raises); where the
decimal instructions take an operation's operands, the lowering puts
`ANVIL_MIR_OP_DECIMAL` in place of the call (its immediate packs the routine
and the operands' types, `backend/common/decimal_mir.h`) and the printer
(`asm/hlasm_decimal.c`) emits the instructions, which every model from S/370
on has. The operation works in three packed fields of 16 bytes (31 digits) in
a frame slot (one per function, which its decimal operations share: they never
overlap), addressed from R14; R0 gathers the result (not R15, which a function
past one base register's reach branches through). An operand comes into a
field by `ZAP` (an IBM zoned one by `PACK` first, then `ZAP` onto itself), an
unsigned one made positive (`OI` of the sign nibble), its scale aligned by
`SRP` (right with a rounding digit of 0, which truncates). Sums and
differences are `AP`/`SP` of two fields, a product `MP` by a multiplier of 8
bytes at most, a quotient `DP` by such a divisor after `ZAP` tested it for
zero, a comparison `CP` (its -1 or 1 loaded on its condition code by `LOCHI`,
`LOCGHI` with 64-bit registers, from the z13, the load-on-condition facility
2; through branches before it). A result is stored by `MVC` of its low-order
bytes once `CLC` (against a zeroed field) and `TM` of an even precision's pad
nibble have set the overflow result, then `ZAP` of the receiver onto itself (a
negative zero made positive); an IBM zoned receiver is `UNPK` of such a packed
copy. To an integer: `CVBG` (z/Architecture, 18 digits) or `CVB` of the
field's last 8 bytes (9 digits, the high word of the `i64` its sign); from an
integer `CVDG` (z/Architecture). The shapes are chosen
(`systemz_decimal_inline`, which the legality hook checks again) so that no
instruction overflows and no division is by zero or too large: whatever the
program mask's decimal-overflow bit, nothing interrupts. The routine stays for
ASCII zoned operands, zoned ones past 16 bytes (`PACK`'s and `UNPK`'s reach),
operands whose aligned digits leave no room in a field, multipliers and
divisors past 8 bytes, conversions past `CVB`'s 9 digits on 32-bit registers
and from an integer there (a register pair). A routine the instructions
replace at every call gets no `EXTRN` (`systemz_declaration_referenced`), so a
program whose decimal operations are all instructions links without the
routines.

## Block memory operations

Copies, moves, fills and compares (doc/IR.md, "Block Memory Operations") are
performed inline on every model in the HLASM forms, under both MVS linkages: the backend's
`mem_lowering` hook (`anvil_systemz_backend_mem_lowering`) answers the shared
expansion whatever routine the module registers, so an HLASM program calls
none.  The Linux s390x form, linked with the C library, answers as the other
GNU targets (`systemz_abi_ops_t.mem_routines`; `anvil_mem_default_lowering`:
the routine the module registers past 8 accesses or for a size known only at
run time, else a loop).  The expansion moves 16 bytes at a time, straight and
in the loops, with the vector facility (z13, the 31-bit S/390 target included:
`VL`, `VST`, a fill's byte splatted by `VREPIB`, or `VLVGB` and `VREPB` for a
byte known at run time), general registers before it and for a compare:
straight loads and stores up to 8 accesses, otherwise a loop, a compare
reading words in their big-endian order unswapped. Not done yet (doc/REVIEW.md
R216): the storage-to-storage forms `MVC`/`XC`/`CLC` up to 256 bytes,
`MVCLE`/`CLCLE` (`ANVIL_FEATURE_ZARCH_CMPMVE`) or `MVCL`/`CLCL` on S/370
above, and `EXRL` (`ANVIL_FEATURE_ZARCH_EXECUTE_EXT`) or `EX` for short
lengths known at run time.

## Validation boundary

`tests/mainframe_mir_lowering_regression.c` exercises source lowering, variant
legality, spilling and HLASM output; `tests/systemz_elf_regression.c` the Linux
form's selection, calls, frames, `va_list` and data, and printer rules both
forms share; `tests/systemz_vector_regression.c` every vector form (and its
operand order) on a z13, the models and targets without them, the vector
registers that are FPRs, calls, displacements and allocation failures. `tests/backend_dispatch_regression.c` exercises the PPC/SystemZ
targets (z/Architecture under both ABIs) through registered backend callbacks,
including unsupported configurations, declarations and empty modules.

The Linux form executes under qemu-s390x: `tests/run_aggregate_abi.sh`
(aggregates by value both ways with clang's code, and as unnamed
arguments; its cases with 16-aligned members need a 16-aligned stack and
stay out),
`tests/run_scalar_variadic_abi.py --arch=s390x` (variadic calls, `va_copy`
and a `va_list` handed to the C library, both ways with clang's code),
`bench/ir/run.sh --arch=s390x` (the kernels against clang, z10 as clang's
default CPU; `--cpu` assembles ANVIL's output with the matching `-march`)
and the MCC execution corpus,
`CC=clang samples/mcc/tests/exec/run_exec_tests.sh --all-opts --arch=s390x
"--target-cflags=--target=s390x-linux-gnu --sysroot=DIR -static -fuse-ld=lld"`
with an s390x C library in DIR (binfmt runs the binaries through qemu).
Clang's unoptimized `tail_recursion_c99` overflows qemu's stack while ANVIL's
-O2 and -O3 loops do not. Those two scripts assemble with clang's integrated
assembler; `tests/run_qemu.py --corpus --arch=s390x` assembles and links
MCC's output with GNU binutils (`s390x-linux-gnu-as` through clang's
`-fno-integrated-as`, and `s390x-linux-gnu-ld`; `--assembler=clang` takes
clang's instead; with `--mcc-flags=-mcpu=z13` it takes `--cflags=-march=z13`, so GNU as reads the
model's instructions, and a qemu CPU that runs them, `--qemu-cpu=max` less
the facilities the model lacks: `max,vxeh=off,vxeh2=off` for the z13,
`max,vxeh2=off` for the z14). The GNU
syntax keeps to what both accept (lowercase extended mnemonics, decimal
immediates, `.L` local labels, `.quad`/`.long`/`.short`/`.byte` pool
entries, `.cfi_*` records): the corpus's text assembled by GNU as 2.47 and
by clang is the same bytes but for alignment fill. `systemz_length_regression`
holds `systemz_instruction_bytes` (the lengths branch reach is measured by)
to the length GNU as encodes for every mnemonic the printers emit. qemu's TCG models CPUs up
to the z15; newer models are checked by unit tests alone.

`tests/mvs_os_linkage_regression.c` checks the OS linkage's statements on
the four HLASM forms (entry and return, value and address lists, 64-bit
integers and doubles, aggregates, variadic definitions, dynamic allocation,
kept FPRs). The S/370 form runs under MVS 3.8 (TK5 on Hercules) through
`tests/run_tk5.py` (doc/HACKING.md, "Testing"): Assembler XF assembles the
bench/ir kernels and the MCC execution corpus (`-O0` and `-O2`) at return
code 0; `tests/tk5/os_linkage.c`, compiled by MCC (`--target=s370-mvs`),
called by `tests/tk5/os_linkage_driver.c`, compiled by GCCMVS, calls back
into it and into PDPCLIB (value lists, `char` and `short` arguments,
doubles and floats, aggregate results and arguments, variadic calls,
64-bit integers, dynamic allocation, recursion: the driver prints each
result); `tests/tk5/os_main.c`, an MCC `main` linked with PDPCLIB alone,
prints its checks through PDPCLIB (MCC writes its strings and character
constants in IBM-1047, as PDPCLIB reads them), every line compared;
`tests/tk5/float_limits.c` compares MCC's `<float.h>` and `<math.h>` values
and its float and double constants, in data and in code, with GCCMVS's (the
expected output records where PDPCLIB or GCCMVS differ by design, R457). `exec`
runs the MCC execution corpus there against clang's build for 32-bit
PowerPC Linux (ILP32, unsigned `char`, big-endian): of its 276 programs,
162 print the same lines and return the same code at `-O2`, 161 at `-O0`
(measured 2026-12-30). What keeps the others apart is the environment more
than the code: PDPCLIB's `printf` has no C99 length modifiers (53 programs
print `%llu` and its kin), its library has neither the libgcc-named helpers
ANVIL calls for 64-bit division, shifts and conversions nor the C99 math
and `<fenv.h>` functions (36 do not link, R447), PDPCLIB's start-up leaves
the HFP significance mask on, so an HFP sum of zero interrupts (S0CF, 5
programs; R271), HFP has no infinity (S0CC, 2), a deep recursion passes
PDPCLIB's stack (S0C4, 1; 2 at `-O0`), printed values follow the character
codes or HFP's precision (11, among them `|`, which Hercules' default table
prints as another character), and MCC refuses 4 static objects aligned
above the 8 bytes the data directives give (an automatic one realigns its
frame: `frame_realign_c11` prints the same lines at `-O0` and `-O2`, measured
2026-12-31), a function whose literal pool passes S/370's one base
register (Z4) and `string_encodings_c11`, whose euro sign IBM-1047 lacks.
MVS 3.8 has neither 31-bit nor 64-bit
addressing: the S/370-XA, S/390 and z/Architecture HLASM forms are checked
by unit tests and by reading their output, and nothing here assembles with
IBM HLASM or binds with the z/OS binder. QEMU's Linux s390x user mode
cannot validate MVS linkage or a GOFF load module.
