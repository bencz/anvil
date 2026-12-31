# ANVIL Backend Development Guide

This document explains how backends work and how to implement new ones.

## Backend Architecture

### Overview

A backend translates ANVIL IR to target-specific assembly code. Each backend is a self-contained module that implements the `anvil_backend_ops_t` interface.

### CPU Model System

Backends can access CPU model information to generate optimized code for specific processors. The context provides:

```c
// Check if a CPU feature is available
if (anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_VSX)) {
    // Emit VSX instructions
} else {
    // Emit fallback code
}

// Get current CPU model
anvil_cpu_model_t cpu = anvil_ctx_get_cpu(ctx);
```

#### Scheduling models

Each CPU model row in `src/core/cpu_table.c` names a scheduling model
(`anvil_sched_model_t`, `include/anvil/anvil_cpu.h`; `anvil_cpu_sched_model`):
the instructions issued per cycle, whether the core issues in order, the
units of each kind (integer, load/store, FP and vector, branch) and, per
instruction class (`anvil_sched_class_t`: ALU, multiply, divide, load,
store, FP add, FP multiply, FP divide, vector, branch), a latency and the
cycles the unit stays busy (more than one only where it is not pipelined).
The class of a MachineIR instruction comes from its opcode, its result's
register class and, for VECTOR and SCALAR, its IR operation
(`anvil_mir_sched_class`); the unit from the class
(`anvil_sched_class_unit`). The figures are coarse, from the vendors'
optimization manuals and timing tables, checked against LLVM's
scheduling models where it has them. The generic rows and the
architecture levels (`generic`, `x86-64-v2` to `v4`, `armv8.1-a` to
`armv9.6-a`) have none, so code for them keeps the lowered order. A new
target or CPU adds one row (a new family one `SCHED_MODEL` entry for each
core it names; Linux s390x shares the z rows).  LLVM has no m68k model: its
figures come from Motorola's user's manuals and the ColdFire core
references alone.

| Target | Models (rows sharing one model) | In order |
|---|---|---|
| x86 | i386, i486, Pentium (MMX), P6 (Pentium Pro to III), NetBurst (Pentium 4, Nocona), K6, K7 (Athlon, XP), K8 (K8, K8 SSE3, K10), Core 2, Nehalem (Westmere), Sandy Bridge (Ivy Bridge), Haswell (Broadwell), Skylake (Skylake-AVX512, Cascade Lake, Cooper Lake), Ice Lake (server, Tiger Lake, Rocket Lake), Golden Cove (Alder Lake to Panther Lake, Sapphire to Diamond Rapids), Crestmont (Sierra Forest, Clearwater Forest), Bulldozer (Piledriver), Zen (Zen 2), Zen 3 (Zen 4), Zen 5 | i386, i486, Pentium |
| ARM64 | Cortex-A53, A55, A510 (A520), A57, A72, A73 (A75), A76 (A77, A78, Neoverse N1), X1 (Neoverse V1), A710 (A715 to A725, Neoverse N2, N3), X2 (X3, X4, X925, Neoverse V2, V3), Apple M1 (M2 to M4), AmpereOne (1A, 1B), Oryon | A53, A55, A510, A520 |
| PowerPC | 601, 603, 604, 750 (G3), 7400 (G4), 7450 (G4e), 440FP, 476FP, e500mc, e5500 (e6500), POWER4 (970, 970FX, 970MP, POWER4+, POWER5, POWER5+), POWER6, POWER7, POWER8, POWER9, POWER10 (Power11) | 601, 603, G3, G4, 440FP, POWER6 |
| SystemZ | G1 (S/370, S/370-XA, G1 to G4), G5 (G6), z900, z990 (z9), z10, z196 (zEC12), z13 (z14 to z17) | up to z10 |
| m68k | 68000 (68010), 68020 (68030, CPU32), 68040, 68060, ColdFire V2 (5206, 5208), V4e (5475) | all |

`anvil_ctx_schedule_model` decides whether lowering hands the model to
the function: with the default mode (`ANVIL_SCHEDULE_DEFAULT`) only an
in-order model from `ANVIL_OPT_STANDARD` (-O2) on; `ANVIL_SCHEDULE_ALWAYS`
(MCC `-fschedule-insns`) every model at every level;
`ANVIL_SCHEDULE_OFF` (`-fno-schedule-insns`) never
(`anvil_ctx_set_scheduling`). The default CPUs of PowerPC 32 (`g3`),
S/370 and S/370-XA (`s370`), S/390 (`g5`) and z/Architecture (`z900`)
issue in order, so those targets schedule at -O2 without `-mcpu`;
x86-64, i386 (`pentium4`), ARM64 and the 64-bit PowerPC targets default
to models that do not. Out-of-order models stay off by default
until an A/B measurement shows a gain on them (doc/REVIEW.md R163).

Every instruction choice that depends on the processor generation must come
from these features, never from the architecture alone: the target
descriptor states what the *architecture* defines (register width, byte
order), the CPU model what the *implementation* adds.  Examples:

| Decision | Feature | Fallback |
|---|---|---|
| PowerPC `fcfid`/`fctidz` | `ANVIL_FEATURE_PPC_64BIT` (970, POWER4+) | magic-number sequence or run-time helper |
| PowerPC `fcfids`/`fcfidu`/`fctiwuz`/`fctiduz` | `ANVIL_FEATURE_PPC_FPCVT` (POWER7+) | `fcfid`+`frsp`, helpers |
| PowerPC `maddld` (a product added in one instruction) | `ANVIL_FEATURE_PPC_ISA300` (POWER9+) | `mullw`/`mulld` + `add` |
| PowerPC `modsw`/`modsd`/`moduw`/`modud`, `extswsli` (a sign extension shifted left, or multiplied by 2^k) | `ANVIL_FEATURE_PPC_ISA300` (POWER9+; the doubleword forms in 64-bit mode) | `divw`/`mullw`/`subf` through r0; `extsw` + `sldi` |
| PowerPC moves between general and floating-point registers for int/FP conversions and bit casts (`mtfprd`/`mffprd`, `mtfprwa`/`mtfprwz`/`mffprwz`; singles by `xscvspdpn`/`xscvdpspn`, with `mtvsrws` on POWER9) | `ANVIL_FEATURE_PPC_DIRECT_MOVE` (POWER8+); doublewords in 64-bit mode only, a 32-bit ABI keeping no doubleword in one register; a word result left as the low word (its readers read only the word, a 64-bit extension being an instruction of its own) | a store and a load through the frame's scratch slot (which a leaf that converts directly does not need) |
| PowerPC FP constants without memory (`ppc_fp_constant_form`): `xxlxor` for +0.0, `xxspltidp` for a value a normal single represents, two `xxsplti32dx` otherwise | `ANVIL_FEATURE_PPC_VSX` (zero); `ANVIL_FEATURE_PPC_PREFIXED` and `ANVIL_FEATURE_PPC_POWER10_VEC` (POWER10+), 64-bit ABIs only (the splats are prefixed) | a load from the function's literal pool (below): `plfd`/`plfs` PC-relative, else the address's high part in r11 and the load at its low part |
| PowerPC 0/1 of a condition register bit (`ppc_emit_cr_bit_value`) | `setbc`/`setbcr`: `ANVIL_FEATURE_PPC_ISA310` (POWER10+); `isel`: `ANVIL_FEATURE_PPC_ISEL`; `mfocrf` of the field: `ANVIL_FEATURE_PPC_MFOCRF` | `mfcr` + `rlwinm` |
| PowerPC FP select on the FP compare before it, without a branch | `xscmpeqdp`/`xscmpgtdp`/`xscmpgedp` + `xxsel`: `ANVIL_FEATURE_PPC_POWER9_VEC` (every predicate but ONE, UEQ, ORD, UNO; only `xscmpeqdp` in a function that reads the FP environment, since `xscmpgtdp` and `xscmpgedp` raise the invalid exception on a quiet NaN, which `fcmpu` does not); a bound by a nonzero constant (`x > c ? x : c` and the other arm orders) one `xsmaxcdp`/`xsmincdp`, whose NaN result is the select's (zeros against each other excluded); `fsel` for x >= 0 (and x < 0 or unordered) against a zero (the values selected are the same), in a function that does not read the FP environment (it raises nothing, where `fcmpu` raises the invalid exception on a signaling NaN): `ANVIL_FEATURE_PPC_GFXOPT` | a compare, a 0/1 value and a branch around one copy |
| PowerPC prefixed forms: `pli` (34-bit constants, or `pli`/`sldi`/`paddi` for 64 bits), `paddi` (adds of a 34-bit constant, frame offsets), `plwz`/`pld`/`pstw`/`plfd`... (34-bit displacements) | `ANVIL_FEATURE_PPC_PREFIXED` (POWER10+), 64-bit ABIs only: the 32-bit ABI clears it (`ppc_abi_ops_t.unusable_features`, read by `ppc_usable_features` for lowering, allocation and the printer), as GCC and LLVM enable prefixed instructions for 64-bit code only | `lis`/`ori`/`sldi`/`oris`/`ori`; the constant built in r0 and `add`; the offset in r0 and the indexed form |
| i386 floating point in SSE2 registers (`asm/gas32_sse2.c`) | `ANVIL_FEATURE_X86_SSE2` (Pentium 4+, the default model, as clang `-m32`) | x87 FPU (`asm/gas32_x87.c`): FPR assignments become frame home slots, `fld`/op/`fstp` per instruction |
| x86 SSE instructions in their VEX forms (`asm/x86_sse_vector.c`: `x86_sse_print2`/`x86_sse_print3`, every SSE instruction both x86 printers print): three operands (`vsubsd %xmm1, %xmm0, %xmm2` computes `xmm2 = xmm0 - xmm1`, no copy into the destination), so the FPR class is not two-address; one `vcmpps`/`vcmppd` for every FCMP predicate; `vpblendvb` for a lane select; FMA3 in its 213 form when the result shares a multiplicand's register, else 231 | `ANVIL_FEATURE_X86_AVX` (Sandy Bridge, Bulldozer and later; never mixed with legacy forms in one function) | the legacy two-operand forms: a copy or a temporary when the result does not share the first operand's register, two compares for `one`/`ueq`, `pand`/`pandn`/`por` selects |
| x86 EVEX forms (`x86_sse_evex_operand`: an instruction naming xmm16 to xmm31 or their ymm forms): `vpandq`/`vpandnq`/`vporq`/`vpxorq` and `vmovdqu64`/`vmovdqa64` for the VEX names (`sse_evex_names`); a lane compare into the mask register `k1` (`vpcmp[u]{b,w,d,q}` with its predicate, `vcmpps`/`vcmppd`) expanded by `vpmovm2{b,w,d,q}`; a lane select by `vpmovb2m` and `vpblendmb`; a mask's any-lane test by `vpmovb2m` and `kmovd`; a masked access by `vpmov{d,q}2m` and `vmovup{s,d}` under `k1` (`{z}` on a load); all ones by `vpternlogd $0xff`; `vextract{f,i}32x4` for the 128-bit extracts. Integer compares with no one-instruction VEX form (`!=`, `<=`, `>=`, the unsigned ones, 64-bit unsigned) take the `k1` form at any register (the AVX-512 rows) | AVX-512 F, VL, BW and DQ with AVX (`X86_EVEX_FEATURES`: Skylake-SP, Ice Lake, Zen 4 and later; a core with VL has the five) | the VEX forms on sixteen registers; 64-bit lane multiplies and unsigned compares stay scalar, 64-bit arithmetic shifts and minimum or maximum reductions too |
| x86 FP select on the FP compare before it, without a branch (`anvil_mir_fp_select`) | a bound (`x > y ? x : y` and the other arm orders) one `maxss`/`minss`/`maxsd`/`minsd`, variables too, in a function that does not read the FP environment; else a mask: with `ANVIL_FEATURE_X86_AVX` one `vcmpss`/`vcmpsd` (every predicate; the quiet ones, such as `GT_OQ` 30, where the function reads the environment) and `vblendvps`/`vblendvpd`, always; without, where both arms are already computed (`anvil_mir_fp_select_mask_wanted`), one `cmpss`/`cmpsd` and `andps`/`andnps`/`orps` (every predicate but ONE and UEQ; only eq, unord, neq and ord where the function reads the environment). SSE on x86-64, `ANVIL_FEATURE_X86_SSE2` on i386 where the temporary it needs fits (`anvil_mir_select_temp_fits`) | the flags of `ucomis*` and a branch around one `movaps`; x87 values branch in the IR lowering |
| i386 x87 compare with `fucomip` | `ANVIL_FEATURE_X86_CMOV` (P6 family) | `fucompp` + `fnstsw %ax` + `sahf` |
| PowerPC decimal sums, differences and comparisons of packed operands (`bcdadd.`, `bcdsub.`; `ppc_decimal.c`), for fields the integer expansion does not take (past 8 bytes, or at `ANVIL_OPT_NONE`) | `ANVIL_FEATURE_PPC_POWER8_VEC` and `ANVIL_FEATURE_PPC_DIRECT_MOVE` (POWER8+), 64-bit registers (ppc64, ppc64le) | the run-time routines (`runtime/anvil_decimal.c`) |
| PowerPC zoned decimals (IBM and ASCII) and conversions with integers (`bcdcfz.`, `bcdctz.`, `bcdcfsq.`, `bcdctsq.`) | `ANVIL_FEATURE_PPC_POWER9_VEC` (POWER9+) | the run-time routines |
| SystemZ IEEE (BFP) arithmetic and constants | `ANVIL_FEATURE_ZARCH_BFP` (S/390 G5+, every z) | HFP only; IEEE formats are rejected |
| SystemZ HFP <-> fixed conversions (`CDFR`, `CFDR`...) | `ANVIL_FEATURE_ZARCH_HFP_EXT` (G5+) | classic unnormalized-add sequence (S/370, G1-G4) |
| SystemZ `LGFI` / `MSGFI` | `ANVIL_FEATURE_ZARCH_EIMM` (z9) / `ANVIL_FEATURE_ZARCH_GIE` (z10) | `LGF` / `MSG` from a literal |
| SystemZ z/Architecture's own instructions (`LARL`, `BRCL`, `RLL`/`RLLG`, `MLR`/`MLGR`) on a 64-bit target | `ANVIL_FEATURE_ZARCH_64BIT` (z/Architecture mode, every z; a z/Architecture target refuses a feature set without it) | S/390 forms on a 31-bit target, whatever the CPU: `L` of an address constant, branches through R15, `MR` corrected |
| SystemZ `AHI`/`CHI`/`MHI` immediates | `ANVIL_FEATURE_ZARCH_IMMREL` (S/390 G1+, every z); `AHI` only under the Linux ABI, which keeps the program mask zero, the MVS linkage adding constants with logical forms (doc/MAINFRAME.md, "The program mask") | register forms or `C`/`CL` from a literal (S/370) |
| SystemZ `NILF`/`OILF`/`XILF` | `ANVIL_FEATURE_ZARCH_EIMM` (z9) | `N`/`O`/`X` from a literal |
| SystemZ `AFI`/`AGFI` (adds and subtracts of a 32-bit constant where the linkage masks fixed-point overflow, `ALFI`/`ALGFI` or `SLFI`/`SLGFI` where it does not; `systemz_adds_immediate`, `systemz_add_constant`), `ALFI`/`ALGFI` and `SLFI`/`SLGFI` for a carry chain's add or subtract of a constant (`systemz_carry_immediate`) | `ANVIL_FEATURE_ZARCH_EIMM` (z9) | `AHI` within 16 bits, else the constant in a register |
| SystemZ `LLGCR`/`LLGHR`/`LGBR`/`LGHR` (a byte or halfword extended into 64 bits by one instruction, which keeps the condition code; `systemz_extend_mnemonic`, every extension and normalization) | `ANVIL_FEATURE_ZARCH_EIMM` (z9) | `N` or `SLL`/`SRA`, then `LLGFR`/`LGFR` |
| SystemZ `CFI`/`CLFI`, `CGFI`/`CLGFI` (compares with a 32-bit immediate) | `ANVIL_FEATURE_ZARCH_EIMM` (z9) | `C`/`CL` from a literal (32-bit), a register (64-bit) |
| SystemZ compares of storage with a halfword immediate (`CHHSI`/`CHSI`/`CGHSI`, `CLHHSI`/`CLFHSI`/`CLGHSI`) | `ANVIL_FEATURE_ZARCH_GIE` (z10); `CLI` (a byte) on every model, `CLIY` with `ANVIL_FEATURE_ZARCH_LONGDISP` | the load, then a register compare with the immediate |
| Scalar operations priced by table (`ANVIL_MIR_OP_SCALAR`: FMA, FSQRT, UMULH/SMULH, ROTL, ABS) | the same tables, `ANVIL_VECTOR_SHAPE_SCALAR` rows: x86-64 and i386 FMA3 (`ANVIL_FEATURE_X86_FMA`, VEX: `vfmadd213sd` when the result's register holds a multiplicand, else `vfmadd231sd` with the addend copied into it; on x86-64, and on i386 with the SSE2 unit (`fp_memory_operands`; the x87 one folds none), a load read only by it is its memory operand where the result's register holds another operand: the addend of `vfmadd213sd`, a multiplicand of `vfmadd231sd`, or of `vfmadd132sd` when the result's register holds the other one; vector FMA3 alike, on x86-64 and i386), `rol`; x86-64 `sqrtsd`, `mul`/`imul` into RDX:RAX, `mov`+`neg`+`cmovs` for ABS (an operand reloaded into the result's register with no scratch free: `test`+`jns`+`neg`, a 32-bit result then moved onto itself, as its zero extension prints nothing); i386 `sqrtsd` with `ANVIL_FEATURE_X86_SSE2`, else x87 `fsqrt`, `mull`/`imull` (32-bit only: a 64-bit high half or rotate would be a register pair), ABS `cmovs` with `ANVIL_FEATURE_X86_CMOV`, else `sar`+`xor`+`sub`; ARM64 `fmadd`, `fsqrt`, `ror`, `umulh`/`smulh` (`umull`/`smull` + `lsr #32` for words), ABS `cmp`+`cneg`; PowerPC `fmadd`, `fsqrt` with `ANVIL_FEATURE_PPC_FSQRT` (970, POWER), `rotlw`, `mulhwu`/`mulhw`, `mulhdu`/`mulhd`, `rotld` and the `sradi` ABS with `ANVIL_FEATURE_PPC_64BIT_MODE` (64-bit modes only, as the GPR splats and reductions), ABS `srawi`+`xor`+`subf`; SystemZ (`systemz_isa.c`, one table and cost hook for every variant) ABS `LPR` everywhere, `MAEBR`/`MADBR` and `SQEBR`/`SQDBR` for IEEE values with `ANVIL_FEATURE_ZARCH_BFP`, high halves in the R0:R1 pair: `MR` on every model (a signed word; corrected for an unsigned one without z/Architecture), and `LPGR`, `RLL`/`RLLG`, `MLR`/`MLGR` with `ANVIL_FEATURE_ZARCH_64BIT` (z/Architecture code on every z CPU, never S/390 code), a signed doubleword's `MGRK` (`ANVIL_FEATURE_ZARCH_MISCEXT2`, z14), `MLGR` corrected by the signs before it.; m68k `fsqrt` (`fdsqrt`/`fssqrt` with the rounding forms) with `ANVIL_FEATURE_M68K_FPU`, `mulu.l`/`muls.l` into a register pair with `ANVIL_FEATURE_M68K_MUL64` (`m68k_scalar.c`). A row's `form` (`anvil_vector_isa_t.form`, `ANVIL_VECTOR_FORM_PLAIN` or a backend's own values) tells the printer how to write a row whose sequence its mnemonic does not spell: x86 `X86_FORM_FMA3` and the accumulate forms (`X86_FORM_SUM_HALVES`, `X86_FORM_SUM_ABSOLUTE_DIFFERENCES`, `X86_FORM_MULTIPLY_ADD_WORDS`/`BYTES`, `X86_FORM_EXTEND_DWORDS`, `X86_FORM_INTERLEAVE_DWORDS`), ARM64 `ARM64_FORM_ACROSS` (an across-lane reduction) and `ARM64_FORM_HALVES` (halves folded with `ext`), PowerPC `PPC_FORM_VSX` (a VSX instruction, its operands named as VSX registers; a plain row is AltiVec), `PPC_FORM_FMA_VSX`, `PPC_FORM_SUM_GROUPS`/`PRODUCTS`, `PPC_FORM_WORDS`, SystemZ `SYSTEMZ_FORM_HIGH_PAIR`/`SYSTEMZ_FORM_HIGH_PAIR_CORRECTED`/`SYSTEMZ_FORM_HIGH_DISTINCT`. No printer reads a row's mnemonic text to choose what it prints: a sequence's other instructions come from the form and the lanes (the x86 FMA operand order, the PowerPC odd products) | priced 0: front ends keep their library call (FMA/FSQRT on G3/G4, on SystemZ under HFP or without BFP, and on m68k without an FPU); division by constants stays a division where the reciprocal costs more (the division cost row); an absolute value the target does not price (a narrow value, a register pair, lanes without a form) is `(x ^ s) - s`, s its sign mask (`anvil_ir_legalize_operations`) |
| Bit counts and byte swaps (`CTPOP`, `CTLZ`, `CTTZ`, `BSWAP`; scalar rows of the same tables) | x86 `popcnt` (`ANVIL_FEATURE_X86_POPCNT`), `lzcnt` (`ANVIL_FEATURE_X86_LZCNT`: AMD K10+, Haswell+), `tzcnt` (`ANVIL_FEATURE_X86_BMI1`), `bswap` (`ANVIL_FEATURE_X86_I486`), 64-bit forms on x86-64 only; ARM64 `clz`, `rbit`+`clz`, `cnt`+`addv` (NEON), `rev`; PowerPC `cntlzw`/`cntlzd`, `popcntb` (`ANVIL_FEATURE_PPC_POPCNTB`, POWER5, with an add of its byte counts), `popcntw`/`popcntd` (`ANVIL_FEATURE_PPC_POPCNTD`), `cnttzw`/`cnttzd` (`ANVIL_FEATURE_PPC_ISA300`), `brw`/`brd` (`ANVIL_FEATURE_PPC_ISA310`, POWER10), `rotlwi`+`rlwimi` swap, the doubleword forms with `ANVIL_FEATURE_PPC_64BIT_MODE` (64-bit modes only); SystemZ `FLOGR` (`ANVIL_FEATURE_ZARCH_EIMM`, z9+), `POPCNT` byte counts (`ANVIL_FEATURE_ZARCH_POPCOUNT`, z196) or full (`ANVIL_FEATURE_ZARCH_MISCEXT3`, z15), `LRVR`/`LRVGR` (every z), all with `ANVIL_FEATURE_ZARCH_64BIT` (z/Architecture code) | x86 `bsr`/`bsf` with a zero fix-up (a `cmov` from R11 on x86-64 and from ECX on i386 with `ANVIL_FEATURE_X86_CMOV`, a branch before the P6), none for a count marked `no_zero_case`; otherwise, or where another route costs less by the target's prices (`anvil_bit_route`: every route of the four operations priced by the cost hook plus the instructions around its counts, the instruction first on a tie; the loop vectorizer prices a scalar count by the same route, `anvil_bit_operation_cost`), `ir_lower_bits.c`: the SWAR count and a multiply, `CTLZ` as the count of the complement of the value smeared right (or a 32-bit count as the 64-bit count of its zero extension less 32 and the zeros a narrower type adds, one subtraction), `CTTZ` by the cheapest of three forms by the target's prices of the counts (`anvil_bit_route`, the instructions around each count included): the population count of the zeros below the lowest one bit (`~x & (x - 1)`), the width less their leading count (for an operand never zero, `bits - 1` less the leading zeros of `x & -x`, one instruction fewer), or a de Bruijn lookup (`x & -x` times a de Bruijn sequence, whose top log2(w) bits index a string literal of the counts plus one (one per function and width), so no count byte ends it; less one, plus `((x & -x) - 1) >>s (w - 1) & w` where the operand may be zero, which indexes the count of 1, 0), first on a tie: POWER5 and POWER6 and SystemZ z196 to z14 take the leading count (their population counts sum byte counts), S/370, S/370-XA, S/390 and z/Architecture before the z9 the table, `BSWAP` by exchanging halves then bytes; values narrower than 32 bits zero-extended (a narrow `CTTZ` with a one above the value, so never of zero), a 64-bit value on a 32-bit target word by word (a leading or trailing count of a value never zero selects between the first word's count and 32 plus the other's, neither with a zero case, where the target selects registers); S/390 and S/370 generic but for `CTTZ`.  A count's zero case goes (MIR `no_zero_case`) where codegen preparation marked its operand nonzero (`operand_nonzero`, doc/OPTIMIZATION.md); only x86 prints one. Lane forms: ARM64 `cnt` (summed with `uaddlp` above 8 bits), `clz` (8 to 32-bit lanes), `rev16`/`rev32`/`rev64`; POWER8 `vpopcnt*`/`vclz*`; POWER9 `vctz*`/`xxbr*`; SystemZ (z13) `VCLZ*`/`VCTZ*`. Without them, and so scalar (open in doc/REVIEW.md V12): x86 (no lane instruction for any of the four; SSSE3 `pshufb` byte swaps and nibble-table counts are not priced yet), ARM64 `CTTZ` lanes and 64-bit `CTLZ` lanes (no instruction; `rbit` and `clz` per byte, then widened, are not priced yet), PowerPC `BSWAP` lanes before POWER9 (`vperm` not priced yet), SystemZ `CTPOP` lanes (`VPOPCT`, bytes on the z13 and every width from the z14) and `BSWAP` lanes (`VPERM`; `VLBR` loads from the z15), not priced yet |
| Byte-reversed loads and stores (a load read only by `BSWAP`, a store of one; MIR `byte_reversed`) | `ANVIL_VECTOR_SHAPE_LOAD`/`STORE` rows: x86 `movbe` (`ANVIL_FEATURE_X86_MOVBE`), PowerPC `lwbrx`/`stwbrx` (every model), `ldbrx`/`stdbrx` (`ANVIL_FEATURE_PPC_LDBRX`, POWER7+), SystemZ `LRV`/`LRVG`/`STRV`/`STRVG` (z/Architecture code); PowerPC's doubleword forms in 64-bit mode; 32 and 64 bits (a 16-bit swap stays in a register: `movbew`, `lhbrx`/`sthbrx` and `LRVH`/`STRVH` are not priced); not volatile accesses | the access and a register swap (ARM64 `rev`) |
| m68k `muls.l`/`mulu.l` 32x32->32, `divs.l`/`divu.l`, `divsl.l`/`divul.l` (`rems.l`/`remu.l` on ColdFire), `extb.l` | `ANVIL_FEATURE_M68K_MUL32`, `_DIV32`, `_EXTB` | `__mulsi3`, `__divsi3`, `__modsi3`...; `ext.w`+`ext.l` |
| m68k floating point in the FPU, `fsadd`/`fdadd`-style rounding forms | `ANVIL_FEATURE_M68K_FPU`, `_FPU_ROUNDING` (68040, 68060, ColdFire) | 68881: extended-precision `fadd` and a store and reload through the frame's rounding slot; no FPU: soft float (`ir_lower_soft_float.c`) |
| m68k `cas.b`/`cas.w`/`cas.l` atomics | `ANVIL_FEATURE_M68K_CAS` (68020 to 68060) | libgcc's `__sync_*_N` routines (no lock-free answer); 64-bit atomics always libatomic's `__atomic_*_8` |
| m68k high product `mulu.l`/`muls.l <ea>,Dh:Dl` (`ANVIL_OP_UMULH`/`SMULH`, a 64-bit product's cross terms) | `ANVIL_FEATURE_M68K_MUL64` (68020 to 68040, CPU32) | priced 0: `__muldi3` |
| Integer division cost (`anvil_backend_ops_t.division_cost`), which division by a constant weighs the reciprocal against | x86 `div`/`idiv` 20 (word) and 40 (quadword); ARM64 `sdiv`/`udiv` 12 and 20, a remainder `ANVIL_MULTIPLY_BACK_COST` (3) more (`msub`); PowerPC `divw` 20 and `divd` 36, a remainder `ANVIL_MULTIPLY_BACK_COST` more (both through `anvil_division_cost_multiplying_back`); z/Architecture `DR`/`DLR` 30 and `DSGR`/`DLGR` 60; the 31-bit SystemZ variants a signed `DR` 5 (instructions, as their `MR` row), an unsigned one `ANVIL_RUNTIME_DIVISION_COST` (a 32-step shift-and-subtract loop); a division wider than the registers (`anvil_arch_info_t.word_size`) `ANVIL_RUNTIME_DIVISION_COST` on every target (a run-time routine; `anvil_ctx_division_cost` applies it, the hooks price register-wide divisions only). x86 and SystemZ price a remainder as its quotient (one instruction yields both). The prices are per target, not per CPU model | not priced (0): the reciprocal is taken wherever the multiply-high is priced |
| x86 shifts by a register count: `shlx`/`shrx`/`sarx` (32 and 64 bits) | `ANVIL_FEATURE_X86_BMI2` (Haswell+) | the count copied into CL, a printer temporary (`x86_gas_shift_count_in_cl`) |
| Sums of 32-bit integers into 64-bit lanes (`ACCUM_SEXT`/`ACCUM_ZEXT`, `long s += int a[i]`) | x86 `ANVIL_FEATURE_X86_SSE41` `pmovsxdq`/`pmovzxdq`; PowerPC `ANVIL_FEATURE_PPC_POWER8_VEC` `vupklsw`/`vupkhsw` (`vmrglw`/`vmrghw` with zero, unsigned) + `vaddudm`; ARM64 `sadalp`/`uadalp` | x86 SSE2 `punpckldq`/`punpckhdq` with a sign mask; scalar loop on POWER7, ppc32 and i386 (no 64-bit reduction or splat: the scalar side is a register pair) and on SystemZ before the z13 (no vector facility); SystemZ from the z13: `VSUMGF` of the zero-extended words, `VMAEF`/`VMAOF` of the even and odd sign-extended ones with ones, into the accumulator (doc/MAINFRAME.md, "Vector facility") |
| 128-bit f32/f64 vectors (SLP, loop vectorizer, `splat`) | `vector_operation_cost`: x86-64 and i386 `ANVIL_FEATURE_X86_SSE2` (`addps`, `shufps`/`unpcklpd`; one table, `x86_sse_isa.c`, and one printer, `asm/x86_sse_vector.c`, for both; i386 without 64-bit integer scalars in lanes), ARM64 `ANVIL_FEATURE_ARM64_NEON` (`fadd v.4s`, `dup`), PowerPC `ANVIL_FEATURE_PPC_VSX` (POWER7+: `lxvd2x`/`stxvd2x`, `xvaddsp`, `xxspltw`, `xxpermdi`), SystemZ `ANVIL_FEATURE_ZARCH_VECTOR` (z13: `VL`/`VST`, the integer lanes `VA*`, `VML*`, `VESL*`, `VCH*`, `VSEL`, f64 lanes `VFADB`, `VFMADB`, `VFCHDB` for IEEE values, `VREPG`/`VLVG*`/`VREPI*` broadcasts, reductions folded by `VSLDB`, accumulations by `VSUM*`, `VMAE`/`VMAO` and `VMALE`/`VMALO`; f32 lanes `VFASB`... from the z14, vector enhancements 1; table and printer in doc/MAINFRAME.md, "Vector facility") | scalar code |
| 256-bit vectors in YMM registers (x86-64 and i386; a second row of a 128-bit one, `x86_sse_isa.c`, except the lane widenings and narrowings, which stay at 128 bits) | `ANVIL_FEATURE_X86_AVX` for FP lanes, `ANVIL_FEATURE_X86_AVX2` for integer lanes and for `fneg`/`fabs` (their masks are integer lanes), broadcasts from a register and selects (Sandy Bridge and Ivy Bridge: FP lanes only; an FP compare's mask and a select's are integer lanes, so 256-bit compares and selects need AVX2); reductions extract the upper half first (`vextractf128`/`vextracti128`); AVX2 shifts each lane by its own count (`vpsllvd`/`vpsllvq`, `vpsrlvd`/`vpsrlvq`, `vpsravd`) | 128-bit vectors. ARM64 (NEON), PowerPC (VSX, AltiVec) and the SystemZ vector facility have 128-bit vector registers only: they take no wider rows |
| The vectorizers' widest vector (`preferred_vector_bytes`) | the widest load row of the backend's table for the CPU (`anvil_vector_isa_widest_bytes`), on x86 narrowed by the CPU model's tuning (`x86_tuning.c`: 16 bytes on Bulldozer, Piledriver and Zen 1, which split 256-bit operations; 32 on the Intel AVX-512 cores and x86-64-v4); `widest_vector_bytes` gives the rows' width for a limit the user sets. 32 bytes on x86 with AVX2, 16 on x86 with SSE2, ARM64 with NEON, PowerPC with VSX, SystemZ with the vector facility (z13) | 0, no vectors (i386 before SSE2, PowerPC before VSX, SystemZ before the z13) |
| A vector load as the memory operand of its only reader, a lane operation shortly after with nothing writing memory between (`x86_sse_memory_operand`: the right operand of a binary lane operation, either of a commutative one, any of an FMA3 whose result's register holds another operand, so no copy is added): `vaddps (%rsi), %ymm1, %ymm0` | both x86 printers; at any address in a VEX form (`ANVIL_FEATURE_X86_AVX`), in a legacy SSE form only where the access states the alignment of its bytes (`anvil_memory_access_t.alignment`, kept in MIR: a legacy memory operand faults when not 16-byte aligned) | the load into a register; ARM64 and PowerPC are load/store architectures, and SystemZ's vector arithmetic (z13) takes registers only, its loads being `VL` |
| vzeroupper before every call, sibling-call jump and return (`x86_gas_clear_upper_vectors`) | a function holding vector vregs above 128 bits (both x86 printers) | none: a function without them leaves the upper halves clean |
| Lane conversions, `fneg`/`fabs` and integer minimum/maximum (`ANVIL_VECTOR_SHAPE_LANES`; `WIDEN_LOW`/`WIDEN_HIGH`/`NARROW` keyed by the cast, the result type and the MIR instruction's `vector_shape`) | the vector tables: x86-64 and i386 with SSE2 `cvtdq2ps`/`cvttps2dq`, `cvtps2pd`/`cvtdq2pd` (high half through `pshufd`), `cvtpd2ps`/`cvttpd2dq` joined by `movlhps`/`punpcklqdq`, `punpckl*`/`punpckh*` with zero or a sign mask (`psrad $31`, or the lanes doubled and `psraw`/`psrad`), `packuswb`/`packssdw` after the lanes are shifted into range, `shufps` for doublewords, `xorps`/`andps` with a mask from `pcmpeqd` and shifts, `pminsw`/`pmaxsw`/`pminub`/`pmaxub`; with `ANVIL_FEATURE_X86_SSE41` `pmovsx*`/`pmovzx*` for low halves and the other `pmin*`/`pmax*`; at 256 bits the conversions in place (AVX), `fneg`/`fabs` and the minimum/maximum (AVX2), each in its VEX form, while widening and narrowing stay at 128 bits; ARM64 NEON `sxtl(2)`/`uxtl(2)`/`fcvtl(2)` (then `scvtf`/`ucvtf`/`fcvtzs`/`fcvtzu` in place), `uzp1`, `fcvtn`/`fcvtn2`, `fneg`/`fabs`, `smin`/`smax`/`umin`/`umax` (and scalar `smin`... with `ANVIL_FEATURE_ARM64_CSSC`); PowerPC VSX `vupkhs*`/`vupkls*`, `vmrgh*`/`vmrgl*` with zero, `vpku*um`, `xvcv*` at one width and widening, `xvneg*`/`xvabs*`, `vmin*`/`vmax*` (with POWER8: `vpkudum`, `vupk*sw`, `vminsd`..., and the narrowing conversions, whose two halves `vmrgew` joins); little-endian swaps doublewords with `xxpermdi` around the conversions that read or write them and joins words with `vmrgew`; SystemZ `VFLCDB`/`VFLPDB` (z13), `VFLCSB`/`VFLPSB` (z14, vector enhancements 1) | no instruction for the cast or lanes: the vectorizers keep the loop or tree scalar (x86 before AVX-512 has no unsigned or quadword conversions, no 64-bit lane minimum before AVX-512; i386 before SSE2 and PowerPC before VSX have no vector table; the SystemZ family's z13 and z14 tables, which have the `fneg`/`fabs` lanes but no rows for lane casts, widening, narrowing or integer minimum/maximum yet (`VUPH`/`VUPL`, `VPK`, `VMN`/`VMX`, `VCDG`...; doc/REVIEW.md R345)) |
| Lane products (`REDUCE_MUL`: the lanes multiplied by halves, as the other reductions are combined) | x86-64 and i386 SSE2 `pmullw` (halfwords), SSE4.1 `pmulld` (words), at 256 bits with AVX2 after the upper half is extracted and multiplied in; ARM64 NEON `mul` by lane arrangement (bytes, halfwords, words); PowerPC POWER8 `vmuluwm` (words) and `vmladduhm` then `vsubuhm` (halfwords: the multiply adds its second operand, which is then taken away), with `ANVIL_FEATURE_PPC_DIRECT_MOVE` for the result | the loop stays scalar: bytes on x86 (no byte multiply) and PowerPC (only the even/odd widening `vmulesb`/`vmulosb`), 64-bit lanes on every target (AVX-512DQ `vpmullq` is a lane row with no `REDUCE_MUL` row yet, R354; POWER10 `vmulld` waits for a POWER10 row), CPUs without the vector unit or feature; the SystemZ family, whose z13 table has no `REDUCE_MUL` rows yet (`VML` by halves, doc/REVIEW.md R345) |
| Dot products of narrow lanes (`DOT_ZEXT`, `DOT_SEXT`, `DOT_ZEXT_SEXT`; `ANVIL_VECTOR_SHAPE_WIDEN2/4`, the MIR instruction's `widening`) | x86-64 and i386 with SSE2 `pmaddwd` for halfwords into doublewords (bytes widened to halfwords first; at 256 bits with AVX2, in its VEX form); ARM64 `sdot`/`udot` with `ANVIL_FEATURE_ARM64_DOTPROD` and `usdot` with `ANVIL_FEATURE_ARM64_I8MM` for bytes into words (the module announces the extension), else NEON `smull`/`umull` (2) with `sadalp`/`uadalp` for a ratio of 4 and `smlal`/`umlal` (2) for 2; PowerPC VSX `vmsumubm`, `vmsummbm`, `vmsumshm`, `vmsumuhm` | no form: the loop stays scalar (signed bytes on PowerPC take the halved form through halfwords, and so do unsigned by signed bytes on ARM64 without I8MM; unsigned halfwords on x86 have no `pmaddwd` form; no target has unsigned by signed halfwords, nor a ratio of 8; only ARM64 sums into doublewords (its NEON rows, from halfwords and words); x86 VNNI `vpdpbusd`/`vpdpwssd` are open in doc/REVIEW.md V10 (AVX-VNNI rows, an EVEX printer for AVX512-VNNI); i386 before SSE2, PowerPC before VSX and 32-bit PowerPC loops, which have no reduction into a general register, stay scalar; so does so does the SystemZ family, whose z13 table has no dot product rows yet (`VME`/`VMO`, `VMAE`/`VMAO`, doc/REVIEW.md R345)) |
| Masked vector accesses (`MASKED_LOAD`, `MASKED_STORE`: the loop vectorizer's masked tail; a count in the `UNIFORM` shape, a lane mask in `LANES`) | x86-64 and i386 `vmaskmovps`/`vmaskmovpd` with a lane mask, 32- and 64-bit lanes, 128 and 256 bits (`ANVIL_FEATURE_X86_AVX`; the store priced at 12 on Bulldozer, Piledriver and Zen 1 to 5, where it is microcoded, `x86_tuning.c`; a lane that is off does not fault, as Intel documents; AMD's manual leaves that to the implementation, and ANVIL, as clang and GCC, takes it as not faulting); PowerPC `lxvl`/`stxvl` with a count (`ANVIL_FEATURE_PPC_POWER9_VEC`, 64-bit registers: the byte count goes in the top byte of r0, and little-endian swaps the doublewords with `xxswapd` to the `lxvd2x` lane order); ARM64 `whilelo` into p0 and `ld1b`/`ld1h`/`ld1w`/`ld1d`, `st1*` on the low 128 bits of the Z register with a count (`ANVIL_FEATURE_ARM64_SVE`) | none: the vectorizer runs the remainder in a narrower vector epilogue or the scalar loop (SSE without AVX, 8- and 16-bit lanes on x86, NEON without SVE, POWER8 and earlier, 32-bit PowerPC, V5; the SystemZ family, whose z13 table has no masked access rows yet (`VLL`/`VSTL`, doc/REVIEW.md R345)) |

### Decimal arithmetic

The decimal operations (doc/IR.md, "Decimal Arithmetic") are calls of run-time
routines. From `ANVIL_OPT_BASIC`, before the optimizer, code generation
expands each sum, difference, move and comparison of packed fields of 8 bytes
at most (`anvil_lower_decimal_ops`, `src/opt/decimal_lower.c`; the operands'
digits aligned within 15 digits, 16 for a move's source) into loads, integer
arithmetic and stores when the backend answers `ANVIL_DECIMAL_LOWER_INTEGERS`
for it (`anvil_backend_ops_t.decimal_lowering`, required:
`anvil_register_backend` refuses a backend without it). A field is loaded as a
big-endian integer in the widest accesses that take its bytes whole
(`anvil_opt_bytes_access_whole`: any address, and a native `BSWAP` on a
little-endian target; bytes otherwise), its digits held four bits each in an
`i64`; digits add by the bias of 6 each (a decimal carry then a binary one,
the bias taken back from the digits that did not carry), a difference adds the
nines' complement and one; the signs are `i32` flags, so selects test integers
rather than materialized `i1` values; a comparison orders the digits as signed
integers, its `(a > b) - (a < b)` result folded with a test against zero
(`const_fold.c`, the three-way compare). The optimizer then sees the accesses:
a receiver read again is forwarded, an invariant operand hoisted where nothing
may write it. x86-64, i386, ARM64, m68k (`anvil_decimal_integer_lowering`) and
PowerPC answer `INTEGERS` for every shape the expansion takes; on POWER8 and
POWER9 too, where the expansion beats `bcdadd.` with its operands staged
through the frame (the `decimal` kernel on a POWER9: 58.5 cycles an iteration,
the BCD lowering 266 to 272, clang's routine calls 487; doc/REVIEW.md R419).
The SystemZ family answers `CALL`: its storage-to-storage instructions take a
field where it is, and raise the data exception an invalid digit or sign
raises. A backend whose CPU has decimal instructions lowers the calls they
take to `ANVIL_MIR_OP_DECIMAL` (`backend/common/decimal_mir.h`: the operands'
types packed in its immediate and the digit rules of a 16-byte packed field;
`anvil_ir_lower_decimal` in `decimal_mir.c`, declared in `ir_lower.h`). The
SystemZ family uses its storage-to-storage instructions on every model
(doc/MAINFRAME.md). PowerPC (`ppc_decimal.c`) chooses by the CPU's features:
an operand is copied right-aligned into a 16-byte frame slot and loaded into a
register pair in big-endian order (on ppc64le the bytes are placed reversed
within each doubleword, so plain `ld`/`std` serve every CPU); scales are
aligned by shifting the pair around the sign nibble; on POWER8 the pair moves
to v0/v1 (`mtvsrd` and `xxpermdi`; `mtvsrdd` on POWER9) for
`bcdadd.`/`bcdsub.`, whose CR6 also decides a comparison; POWER9 adds
`bcdcfz.`/`bcdctz.` for zoned operands of 16 digits (a zoned operand is padded
with its zero digit, as `bcdcfz.` requires of every byte) and
`bcdcfsq.`/`bcdctsq.` for the integer conversions. A move between packed
decimals needs no BCD instruction: the pair's shifts do it on every 64-bit
CPU, the source's sign made C or D (D for B). The result is checked for the
digits its receiver drops, cut, made a positive zero where it is one, and its
last bytes stored. r5-r12 and f0 are the operation's scratch registers; v0 and
v1 are the printer's own. Multiplication and division have no BCD instruction
and call the routines; so does everything on a 32-bit target (the field takes
four of its registers). `tests/run_decimal_runtime.sh` runs them under qemu's
POWER8 and POWER9 models. The other targets call the routines for the shapes
the expansion does not take. On m68k, `abcd` and `sbcd` (absent on ColdFire)
add and subtract one byte of packed digits with no sign handling; the backend
does not use them: the expansion adds 16 digits in a few word operations,
where `abcd` takes one instruction per byte through the extend bit and memory.
i386 `daa` and `das` adjust one byte of the accumulator after a binary add;
the expansion's bias does every digit of a word at once, and x86-64 has
neither.

`anvil_ctx_set_cpu()` accepts a model from the same family when it runs the
context's architecture (x86-64 CPUs for i386, 64-bit PowerPC CPUs for ppc32 and
ppc64le, z/Architecture CPUs for ESA/390); `anvil_cpu_model_lookup(arch, name)`
finds a model by name among those that run the architecture (names such as
"g4" exist in both the PowerPC and S/390 families; e.g. MCC's `-mcpu=power7`).

The CPU catalogue (`src/core/cpu_table.c`) holds the models, their other
names, each model's loop costs (its loop buffer and the issue slots a taken
branch leaves empty, `anvil_cpu_loop_costs`, the inputs of the unroll
policy: doc/OPTIMIZATION.md, "Unroll Policy"), and one feature table per
architecture family: each feature's name and the features its
instructions build on. The context's feature set is
always closed under that table (a model's set, the enabled features with
what they need, less the disabled ones with what needs them), so a backend
that reads AVX-512 VL may rely on AVX2. A feature whose instructions the
assembler takes only once told carries the extension's name in the table,
and a row whose instructions the printer emits is marked `printed`: the
ARM64 module header announces each printed extension the CPU has
(`.arch_extension lse` after `.arch armv8-a`), and no other, so the
header names an extension in the one place its instructions are added.
The printed ARM64 rows are LSE (`ldadd`, `cas`, ...), RCPC (`ldapr`),
DOTPROD and I8MM (`sdot`, `udot`, `usdot`), CSSC (scalar `smin`, `smax`,
`umin`, `umax`) and SVE (the masked vector accesses: `whilelo`, `ld1b` to
`ld1d`, `st1b` to `st1d`); the rest of what the printer emits is the Armv8.0
base and NEON.
A feature some modes of a family lack names those that have it (`archs`):
CMPXCHG16B, APX and CMPccXADD are x86-64 only, so i386's mask, names and
model sets leave them out. The other families have no such feature: a
64-bit PowerPC runs every instruction in 32-bit mode, and a z/Architecture
model on the S/390 target runs in z/Architecture mode (AMODE 31). Performance facts of a model that are
not instruction sets live in the backend, keyed by model, with the code
that reads them: PowerPC's `ppc_codegen.c` lists the cores whose multiply
is slower than a shift and a subtract (POWER8 and later), whatever their
vector features.

The PowerPC catalogue covers the classic cores (601, 603, 604, 750, 7400,
7450), the 970 and POWER4 to Power11, and the Book E cores with a classic
FPU (440FP, 476FP, e500mc, e5500, e6500). The e500v1/e500v2 cores (MPC85xx)
are not modeled: their floating point is the SPE's, in the general
registers, an ISA no ANVIL backend emits.

**Instruction selection facts.** `src/backend/common/mir_isel.c` gives every
MachineIR printer the same facts: which GPR vregs hold a known constant (their
only definition is a `MOV` of an immediate), how often each vreg is used, and
which constant `MOV`s are still needed.  Each printer supplies one callback
saying which operands it encodes as immediates (x86 imm32: any constant of a
32-bit operation, modulo 2^32, and a sign-extended one of a 64-bit
operation; ARM64 12-bit arithmetic immediates, plain or shifted left 12
(`arm64_arith_immediate`, adds, subtracts and compares), and bitmask
immediates; PowerPC 16-bit D-forms and, for an add, `addis` of a multiple
of 2^16 (`ppc_shifted_simm16`) and ISA 3.1's 34-bit `paddi`; SystemZ by CPU
facility, an add `AHI`'s halfword or `AFI`/`AGFI`'s fullword, their logical
forms under the MVS linkage), so a folded
constant never occupies a register.  `mir_isel.h` also holds `anvil_mir_isel_fits_int16` (a signed
16-bit field, PowerPC's and SystemZ's `simm16`); every printer, like
MachineIR's frame layout, takes a value's bytes from `anvil_mir_size_bytes`
(`anvil_internal.h`).  A zero extension from 32 bits in the same register
prints nothing after an operation whose 32-bit form clears the upper half
(`anvil_mir_isel_writes_zero_extended`:
x86-64 and ARM64; their scalar forms too, bit counts, byte swaps and
byte-reversed loads, rotates, high multiplies, all ending in a 32-bit register
write).  The isel facts also bound how many low bits a value
defined once may occupy (`anvil_mir_isel_zero_extended`: a non-negative
constant, an AND with one, a ZEXT, a load or reload the target prints
zero-extending, a logical shift right (below a word, of an operand itself
bounded within its width: a narrow form keeps the register's upper bits), a
truncation of a value
bounded within the truncated width, a bit count of an operand bounded within
the count's width (at most that width: a count of a zero-extended byte needs
no mask after it), a compare's 0 or 1, integer or FP
(`anvil_mir_op_is_any_compare`: every printer leaves the whole register 0 or
1; `condition_flags_regression` widens and stores each FP predicate's value
on every target); then, for word-wide values whose operands are bounded and
defined once, a shift left by a constant, an ADD, OR or XOR; every printer
writing each of them whole, but for a narrower form the rule covers by
asking its operand bounded (the shift right): x86-64 computes the other
operations and copies below 32 bits at 32 bits, as i386 does; a printer
whose 32-bit forms keep a 64-bit register's upper half, SystemZ, reads the
facts within the low word only); an extension of such a
value is a copy, a sign extension too when the bound is below the source's
width (its sign bit is clear), so an index `((x & 15) << 4) + (x & 15)` in a
signed `int` needs no `movslq` (x86-64) or `extsw` (PowerPC); ARM64 folds
either extension into the address.  A shift or mask by a constant read only by another
(`anvil_mir_rotate_mask_pair`, `rotate_mask.h`) is one rotate-and-mask where
its mask is one run of ones the target spells: PowerPC `rlwinm`/`rldicl`/
`rldicr`/`rldic`, SystemZ `RISBG` (general-instructions extension), ARM64
`ubfx`/`ubfiz` (the field taken to or from bit 0). ARM64 also folds
`(x << a) >> b` with a sign into `sbfx`/`sbfiz`, and a sign extension read
only by a left shift by a constant into `sbfiz`
(`mir_fold_sign_extension_shift`; PowerPC's is `extswsli`, ISA 3.0, from a
word). x86 has no rotate-and-mask, and SystemZ no sign-extending one.  A mask's run of ones may wrap around the word
(`anvil_rotate_mask_bit_range`, the one description ARM64's bitmask
immediates also use): PowerPC `rlwinm` with begin past end (in 64-bit mode
followed by `rldicl d, d, 0, 32`, which clears the high word, where the isel
facts take the result as zero-extended; `rlwimi` alike), two `rldicl` for a
64-bit wrapping mask or a
run in the middle (`rldicl`+`rldicr`), SystemZ `RISBG` with begin past end.  A
zero extension of a byte, halfword or word counts as an AND with the
source's bits, so `(u64)w << 3` is one `rldic`, `RISBG` or `ubfiz`; on
ARM64 not where the extension prints nothing (its source a 32-bit result in
the same register), so the shift may still fold into its reader as a
shifted operand (`eor x, x, y, lsl #3`).  A field inserted under a mask, `(x & ~M) |
((y << s) & M)` (or `y >> s`, or `y` itself, M one run, wrapping on PowerPC's
32-bit form and in SystemZ's 64-bit masks; `anvil_mir_bitfield_insert`), keeps x's other bits in
one instruction: ARM64 `bfi`/`bfxil`, PowerPC `rlwimi`/`rldimi`, SystemZ
`RISBG` without the zero bit (general-instructions extension).  The base
may also be a zero extension where the field is every bit above its width
(`(zext(b) << 32) | zext(a)`, two words packed): the insert writes those
bits of the base's register, whatever they held, so the extension prints
nothing.  Codegen preparation puts a field shifted into place second in its
OR (`order_inserts`), so a two-address target writes the result over the
base, the insert's register.  x86 has no bit-field insert instruction: the
AND and OR stay, and an extension whose only reader shifts it left past
the bits it adds prints as a copy (`anvil_mir_isel_extension_unobserved`),
so two packed words are `shl`, `movl` and `or` on x86-64 and two loads on
i386.  A NOT, or
an XOR with all ones, read only by an AND, OR or XOR of registers, and a
NOT of one of those (`anvil_mir_isel_complement`, one query for both), is
one instruction: ARM64
`bic`/`orn`/`eon` (`eon` also for the complemented XOR), PowerPC
`andc`/`orc`/`eqv` and `nand`/`nor`/`eqv`, x86 `andn` (AND only) with
`ANVIL_FEATURE_X86_BMI1`, SystemZ `NCRK`/`OCRK`/`NXRK` and
`NNRK`/`NORK` (and the `G` forms) with `ANVIL_FEATURE_ZARCH_MISCEXT3` (z15).
A 64-bit product of two 32-bit values extended the same way
(`anvil_mir_isel_widening_multiply`) multiplies the words: ARM64
`smull`/`umull`, and `smaddl`/`smsubl`/`umaddl`/`umsubl` with an add or
subtract (the multiply-add below), SystemZ `MSGFR` for one sign-extended
factor times a register (no unsigned form into one register, `MLR` writing
the product to an even/odd pair: `LLGFR` and `MSGR` stay; a constant
factor keeps the immediate multiply), PowerPC 64-bit `mullw` for two
sign-extended words where an extension would print (`extsw`, or the `mr` of
one already extended; in 64-bit mode `mullw` leaves the whole signed
product), words already extended in place keeping `mulld`, which ISA 3.0
can make `maddld` (no unsigned form, `mulhwu` giving only the high word:
`mulld` of the extended values stays); x86-64 has no such form (`imul` of
the extended values; the one-operand `imul` splits the product into
EDX:EAX).  A printer folding both extensions starts at the earlier one
(`anvil_mir_isel_widening_start`).  These folds and the
older ones (shifted operands, bit-field moves, multiply-adds, loads as
operands, extending loads, test under mask) meet on shared instructions:
each printer asks one predicate (`mir_claimed`, `ppc_claimed`,
`systemz_claimed`, `x86_gas_claimed`) whether a pending fold already prints
an instruction or prints it as part of another, and the later fold yields
(but a SystemZ load or incoming argument read by a logic operation a z15
complement fold prints stays a register, `systemz_complement_reads`: the
storage form would need an `XG` of a literal after).
The values these folds
read from registers must be printed there (not `anvil_mir_isel_in_place`):
a constant every reader takes as an immediate, such as one the allocator
rematerialized next to its reader, never has its register written.  ARM64's
post-indexed access moves its base's increment ahead of every read printed
after it, so it is refused while a pending fold still reads the base
(`mir_pending_reads_gpr`); pre-index and PowerPC's update forms move the
write later instead, past reads the folds' own checks already see.
A load read only by an extension is one extending load:
x86 folds it into the extension (`movsbq`/`movswq`/`movslq`, `movzbl`/`movzwl`,
`movl` from memory), ARM64 and SystemZ load straight into the extension's
register when it comes right after (`anvil_mir_isel_extending_reader`;
`ldrsb`/`ldrsh`/`ldrsw x`, `ldrb`/`ldrh`/
`ldr w`; `LGB`/`LLGC`/`LGH`/`LLGH`/`LGF`/`LLGF`), and PowerPC's loads already
extend to the whole register (`lha`, `lwa`, `lbz`, `lhz`, `lwz`).  A signed
narrow load whose sign no reader observes loads zero-extended (codegen
preparation's `sign_unobserved`, `src/opt/codegen_prepare.c`): its readers
compare at its width, extend it with zeros, truncate or store it, or pass
the question on through same-width integer operations whose low bits depend
only on their operands' (add, subtract, multiply, bitwise, shift left,
negate, a signedness bitcast); PowerPC then loads with `lbz`/`lwz`, whose
update forms `lwa` lacks.  A multiply by a
constant runs without the multiplier where `anvil_mir_isel_mul_form` says
how: by 2^k a shift on every target; by 2^k + 1, x + (x << k), one `lea`
(scales 2, 4, 8) on x86 and one `add` of a shifted register on ARM64, while
PowerPC (`mulli`) and SystemZ (`MHI`/`MGHI`) keep their one-instruction
multiply; by 2^k - 1 (k >= 3), codegen preparation writes (x << k) - x
(below).  A shift by 1 to 3 (or a multiply by 2, 4 or 8) of a 32-bit or
pointer-wide value read only by an add shortly after is that add's scaled
index on x86 (`leaq (%rdi,%rsi,8), %rax`, a constant addend the
displacement), as ARM64 adds a shifted register; PowerPC and SystemZ have
no shifted add, so the shift stays.  On 32-bit targets a 64-bit multiply by a
constant whose high word is zero, or the low word's sign, or by an operand
of such an origin (below), multiplies no cross term by that word
(`pair_origin`), and a select of two such operands of
one kind (an extension and a constant that fits it, as `h ? (long long)c : 1`)
is one too: it picks a whole pair, so its high word follows its low word, and
the high word's select, read by nothing, goes.  A product of two registers read only by an add, or subtracted from
another value, shortly after is one multiply-add where the target has it
(`anvil_mir_isel_multiply_add`; ARM64 `madd`/`msub`, PowerPC `maddld` with
`ANVIL_FEATURE_PPC_ISA300`, which has no subtracting form; one product pending
at a time; never with a factor or the addend held in no register,
`anvil_mir_isel_in_place`); x86 and SystemZ have no integer multiply-add.  An add whose
unsigned overflow (`s u< a`, after it) is extended, added to x and the sum
added to y, or a subtract whose borrow (`a u< b` or `b u> a`, before it,
its extension before or after the subtract) is subtracted the same way,
consecutive in printed instructions (moves of constants that print nothing
may sit between; two vregs of one constant are one operand; the move of a
constant into a register for the compare alone, a compare that takes no such
immediate, may sit right before the compare and prints nothing with it,
`anvil_mir_isel_carry_t.constant`), is one carry
chain (`anvil_mir_isel_carry_chain`): the add or subtract sets the carry
and x + carry + y is one add with carry, on values as wide as the
registers: x86 `add`/`sub`/`neg` then `adc`/`sbb` (an immediate x as the
`mov` of one, and 0 - y - borrow as `adc $0; neg`), PowerPC `addc`/
`addic`/`subfc`/`subfic` then `adde`/`subfe`, `addze`/`addme` (y = 0 or
-1) and `subfze` (x = 0; another immediate x goes into r0 by `li`), ARM64
`adds`/`subs` then `adc`/`sbc` (after `subs` the carry flag is the absence
of a borrow, which `sbc` reads; a constant c added is `subs` of -c, whose
carry is the same), and z/Architecture's logical adds and subtracts
(`ALR`/`SLR`, their G, K and storage forms, and with the extended-immediate
facility `ALFI`/`ALGFI` and `SLFI`/`SLGFI` of a constant's magnitude,
`systemz_carry_immediate`; not `AHI` or `AFI`, whose condition code tells
no carry) then `ALCR`/`SLBR`; on ARM64 and SystemZ x is in a
register, and the step reads no folded product or shift on any target.  A
compare that no such add or subtract precedes, extended and added to x
(subtracted from it), is a step whose carry is the compare's own where a
compare leaves it (`anvil_mir_isel_carry_step`): x86 `cmp` then `adc`/
`sbb`, z/Architecture `CLGR b,a` (condition code 2, the carry, when a u<
b) then `ALCGR`, or a logical subtract into R0 then `SLBGR`, ARM64 `cmp`
then `sbc`, PowerPC `subfc` into r0 (or `addic` of -c into r0) then
`subfe`/`addme`/`subfze`.  ARM64 and PowerPC have no compare whose carry
is a u< b, so an added condition stays `cinc` there and the condition as
a value on PowerPC; PowerPC 64 takes no 32-bit chain, whose carry is the
register's.  One state machine finds chains and steps in printing order
for the four printers (`anvil_mir_isel_carry_next`), each telling by a
callback which it prints: not one whose members another fold (a product,
a shift, a counted loop's instruction) prints, nor one whose operand
holds no register.  S/390 has no add with carry before z/Architecture
(`ALCR` and `SLBR` came with it and the CPU models stop at G6), so its
pairs keep the compare.  A load the chained add reads stays a load
(`anvil_mir_isel_load_operand`).  ARM64 spells an extension of an 8-, 16-
or 32-bit value read by an add, or as a subtract's right operand, as that
instruction's extended register operand (`add x0, x0, w1, sxtw`; `uxtb`,
`uxth`, `uxtw`, `sxtb`, `sxth`), unless the extension prints nothing (a
copy in its own register, `mir_extend_form`): the extended form saves no
instruction there and some cores run it a cycle slower than a plain add.
It branches on `x < 0` and `x >= 0` by
the sign bit (`tbnz`/`tbz` #31 or #63).  x86 and PowerPC have no add of an
extended register, so their extensions stay instructions of their own
(z/Architecture's zero extension is `ALGFR`/`SLGFR`, and its sign
extension `AGFR`/`SGFR` where the program mask is off, MAINFRAME.md); x86
already tests a register against zero with `test` (then `jl`/`jge`), and
PowerPC and SystemZ have no branch on one bit of a register, their compare
with zero and branch being no longer.  A conditional branch reaches
±32 KiB on PowerPC (`bc`) and as ARM64's `tbz`/`tbnz`, ±1 MiB as ARM64's
`b.cond` and `cbz`: the ARM64 and PowerPC printers record each one with
its reach and the block labels (`anvil_branch_reach`,
src/backend/common/branch_reach.h), measure the printed text (an
instruction per line, alignment padding at its largest; a printer's
`instruction_bytes` hook sizes lines of other widths: a PowerPC prefixed
instruction counts 12 bytes, its 8 and the nop the assembler inserts so
that it does not cross a 64-byte boundary), and spell a
branch whose target lies farther as the opposite branch over an
unconditional one, repeating until no distance grows past its reach.  The
SystemZ printer, whose instructions take 2, 4 or 6 bytes, counts the bytes
before each label and branch itself and records each relative branch to a
block (64 KB) with its far form (`BRCL`, or through R15 on S/390,
MAINFRAME.md).  x86 assemblers choose the branch width themselves.

Conditions are one shared description (`src/backend/common/mir_cond.h`): a
condition is the set of outcomes a compare may have (less, greater, equal,
unordered) under an order (signed, unsigned, floating point), its inverse
the complement within that order, its swap the exchange of less and greater.
`anvil_mir_cond_of` reads it from an integer compare or one of the 16 FCMP
predicates.  Each printer lists its condition codes once, as outcome sets
(x86 `e`, `p`, `a`...; ARM64 `eq`, `mi`, `vs`...; PowerPC CR0's four bits;
SystemZ a mask of condition codes 0-3, HFP never setting 3), and the shared
helpers choose a code for a condition or its inverse, or the two codes
whose union it is (`anvil_mir_cond_decide`), the conditional branches with
the layout's fall-through (`anvil_mir_cond_branch_plan`: up to two
conditional branches and a jump; `anvil_mir_layout_branch` for register,
bit and counter tests) and the vector FCMP plan (`anvil_mir_vector_fcmp`
over the target's table of lane compares as outcome sets: one compare or
two or'ed, operands swapped, the complement taken where that needs fewer
compares or where the lane compares hold no unordered outcome; x86
`cmpps`/`cmppd` by predicate immediate, with AVX the VEX table, whose
immediates up to 15 give every predicate one compare; ARM64 `fcm*`,
PowerPC `xvcmp*`).
A floating-point condition two codes decide (OEQ and UNE on x86,
ONE and UEQ on ARM64, the two-bit sets on PowerPC) is two conditional
branches, two conditional selects or one branch around one
(`anvil_mir_select_plan`, shared by x86 and ARM64: a branch over a code
where the destination already holds the taken value, or over every code
where the taken arm cannot be a conditional move's source), a `set`
behind a branch on x86, `cset` and `csinc` on ARM64, and on PowerPC one
`cror` (`creqv`, `crxor` for always and never) into a spare CR bit that
`bc`, `isel` and `mfcr` read.

An FP select whose condition is the FP compare right before it, read by
nothing else, is one shape for every target (`anvil_mir_fp_select`): its
compare's operands and condition, its arms, and whether it is a bound,
C's `l > r ? l : r` or `l < r ? l : r`, which gives `r` for a NaN and for
two equal values.  An arm is a compared operand where it is the same
register value or a constant of the same width and bits (allocation
rematerializes a constant for each reader).  The select picks the compare's operands by an order
compare; a select that takes the other operand where they are equal is a
bound only when one operand is a nonzero constant (equal values are one
value but for +0 and -0), and a target whose maximum does not give the
second operand for two zeros takes a bound only then.  x86 (x86-64, and
i386 with SSE2) prints a bound as `maxss`/`minss`/`maxsd`/`minsd`,
variables included, and otherwise a mask of one `cmpss`/`cmpsd` (for the
condition or its inverse, whichever arm the destination holds) with
`andps`, `andnps` and `orps`; PowerPC POWER9 `xsmaxcdp`/`xsmincdp` by a
nonzero constant (implementations disagree on two zeros) and else a VSX
mask with `xxsel`.  ARM64 already selects by `fcsel` after `fcmp`, and its
`fmax`/`fmaxnm` differ from the select, which gives its second arm on any
NaN: `fmax` returns a NaN, `fmaxnm` the number even where the second arm is
the NaN, and both order +0 above -0.  SystemZ with vector enhancements 1
(z14, binary FP) prints a bound by a nonzero constant as `WFMAXDB` or
`WFMINDB` (`SB` for 32 bits) in mode 2, C's `l > r ? l : r` (the mode
clang selects for that shape on z14, beside 0.0 too, which ANVIL leaves to
the branch until the Principles of Operation's table of the mode is read
for two zeros), on the FPRs, which are V0 to V15's leftmost doublewords
(`systemz_fp_bound`), in a function that does not read the FP environment
(the exceptions the mode raises on a NaN are not confirmed to be the
compare's; clang keeps the compare under strict exception behaviour); its
other FP selects branch: a
mask needs `VSEL` on vector registers, which the HLASM printer does not
allocate.  SSE4.1's legacy `blendvps` is not used: it reads the mask in
XMM0, which the allocator assigns; with AVX the three-register
`vblendvps` is.

The legacy x86 mask is a cost choice (`anvil_mir_fp_select_mask_wanted`,
shared for any target whose mask is longer than its branch): its copy,
compare and three logical operations replace a compare, a branch and one
copy, which pays where the branch mispredicts.  Without branch weights
(the IR carries none yet; the rule is where they go) it takes the mask
where both arms are already computed values, read elsewhere as well or not
made for the select by arithmetic of their own (an add, a multiply, a
negation, a conversion, another select): an arm made for the select alone
marks a branch if-conversion folded, `y > c ? y - c : y`, which keeps its
branch. The VEX mask (`vcmpss` into the destination, or the temporary
where the destination holds an arm, then `vblendvps` of the arms) and
PowerPC's VSX mask (`xscmp*dp` and `xxsel`) are shorter than the compare,
branch and copy, so they are always taken.  A bound is taken wherever its
form needs no temporary it cannot have.  The legacy `cmpss`/`cmpsd`
relations (lt, le, nlt, nle), the VEX predicates 1, 2, 5, 6, 9, 10, 13 and
14, `maxss`/`minss` and PowerPC's `xscmpgtdp`/`xscmpgedp` raise the
invalid exception on a quiet NaN, as C's `<`, `<=`, `>` and `>=` may; the
branch's `ucomiss` and `fcmpu` raise it on a signaling NaN only.  So that
a select raises no flag its branch would not, a function that reads the FP
environment (`anvil_mir_func_fp_environment_kept`) takes the quiet forms
alone: no x86 bound, the quiet VEX predicates
(`x86_sse_fp_quiet_compares`: LT_OQ 17, LE_OQ 18, GE_OQ 29, GT_OQ 30 and
the unordered ones), the legacy eq, unord, neq and ord, and `xscmpeqdp`;
the other selects branch. `xsmaxcdp`/`xsmincdp` raise it on a signaling
NaN only and stay.  SystemZ's z14 bound (`WFMAXDB`/`WFMINDB`) is not taken
in such a function, under either linkage, and m68k prints no FP select
without a branch, so neither raises a flag its branch would not; the FP
operations such a function keeps stay through the shared MachineIR rules
on both.  On i386 the SSE2 temporary, XMM4, is in the
allocator's pool (last): an instruction that may write it declares it as
scratch, and a select does so only where one register more than it holds
fits in the pool (`anvil_mir_select_temp_fits` over
`anvil_mir_class_pressure`, the registers of the class each instruction
needs at once), a bound only where two more fit: it needs the temporary
in one allocation alone, and taking it where the values live across it
fill the rest (an unrolled body's accumulators) sends them to the stack;
elsewhere a select whose form needs the temporary branches
(a legacy mask, a legacy bound whose destination holds the operand it
reads second, a VEX mask whose destination holds an arm), since the
temporary would cost a spill.  The select's scratch keeps its own operands
out of XMM4, not the compare's, which die at the compare: a legacy mask
whose compare reads XMM4 branches too (the VEX compare reads its operands
before it writes).  The branch needs no temporary: where the destination
holds the arm its first copy would overwrite, it branches to a copy of the
other arm instead.  x86-64 keeps its temporary outside the pool
(`fp_temp`: SysV xmm15, Win64 xmm5), so its selects need no estimate.  On
a two-address class the allocator hints a select's result first toward an
arm only the select reads (below).

The printers read the flags of a compare wherever its result is only a
condition: every reader a `BR_COND` or `SELECT` of its block, or with
several readers a `ZEXT` before the last, with nothing between that
changes the flags (`anvil_mir_isel_flag_readers`, integer and FP compares
alike; what changes them is the target's `anvil_mir_keeps_flags_fn`: x86
keeps them across moves, loads (incoming stack arguments too), stores,
frame addresses, non-zero constants, extensions, floating-point arithmetic
(not `NEG` and `FABS`, which i386 PIC computes on the stack) and, once
allocated, an integer add, subtract or multiply its printer writes as
`lea` (`arith_lea`, the printer's own choice), not one a load or incoming
stack argument may fold into (`anvil_mir_isel_reads_folded_load`); a symbol's address adds the
GOT's offset in i386 PIC; ARM64 across every arithmetic operation but a
carry chain's add or subtract (`adds`, `subs`), as it sets the flags only
in its explicit forms
(`anvil_mir_isel_leaves_explicit_flags`); PowerPC across the same but
`and` (`andi.` records) and integer division and remainder; SystemZ across
copies, stores, general-register constants, symbol addresses and spill
accesses a 12-bit displacement reaches, reloads needing no extension, and
extensions printed with no mask or shift, `systemz_extend_form`; m68k
across moves into an address register and the FPU's moves for an integer
compare, `m68k_keeps_flags`, and across every instruction that neither
calls nor reads or writes a floating register for an FPU compare, whose
condition lives in the FPU's status register, `m68k_keeps_fp_condition`).
A `ZEXT` reader reads the compare's
0/1 value, which the printer sets from the flags right after the compare,
keeping them (x86 `setcc`, ARM64 `cset`, PowerPC `setbc`, `isel`,
`mfocrf` or `mfcr`, `ppc_emit_cr_bit_value`,
SystemZ `LOCGHI`/`LOCHI`, `LOCGR`/`LOCR` or a branch, m68k a branch around
`moveq` for an FPU compare; its integer `scc` needs an `and.l`, which sets
the flags, so an integer compare with `ZEXT` readers is not read from the
flags); on ARM64 a single one whose only reader is
an add before the last reader is `cinc` there instead
(`anvil_mir_isel_flag_reader_add`).  Every ARM64 fold takes an instruction
only where no other prints it (`mir_claimed`: a folded shift, product or
bitfield, an insert, a complement or a widening product, an extension
folded into its reader, its load, a `cinc` or a
`csetm`, a `cinc`, `csetm` or select arm, an AND's test, a pair's second
access, a post-indexed access's add and a carry chain; the pair,
pre-index and post-index folds also refuse an access already pre-indexed
and a base that is no whole address, `anvil_mir_isel_whole_address`), so
`cinc` never takes an add printed with a folded operand, nor a fold an
add printed as `cinc`.
The compare is printed once and every reader branches
(x86 `j<cc>`, ARM64 `b.<cc>`, PowerPC `b<cc>`/`bc`, SystemZ `BRC` under the
compare's mask, m68k `j<cc>` or `fj<cc>`: every FPU predicate is one
code) or selects (x86 `cmov`, ARM64 `csel`/`fcsel`, PowerPC `isel`
with `ANVIL_FEATURE_PPC_ISEL`, SystemZ `LOCGR` (`LOCR` on the S/390
target's 32-bit registers) with `ANVIL_FEATURE_ZARCH_LOADSTORE`, or, where the CPU has no conditional move,
one branch on the flags around one copy) on its flags; a 0/1 value is
`setcc` (x86), `cset` (ARM64), `setbc`/`setbcr`, `isel`, or `mfocrf` or
`mfcr` and `rlwinm` (PowerPC), `LOCGHI`/`LOCHI`, `LOCGR`/`LOCR` or a
branch around `LA` (SystemZ).  Before allocation
`anvil_mir_gather_flag_readers` moves each instruction between a compare
and its last reader that the target says changes the flags (a zero
constant on x86, an add on SystemZ, another compare): to before the
compare with the values in that span it reads (a compare with its own
readers there), else after the last reader when that is not a branch,
with what reads it in the span; only pure operations, compares and selects
clobbering nothing and defining no fixed register move, and one reading a
fixed register only rises.  x86 selects move a constant arm into the
destination (`x86_gas_use_takes_immediate`: the other arm a register and
a condition the select plan decides without moving the constant
conditionally, `select_takes_constant`: a register tested against zero,
an integer compare, or an FP one but `oeq` with the constant in the else
arm and `une` with it in the then arm, which no codes decide that way
round; `cmov` from the register arm under the codes, or, where the
destination already holds the register arm, a branch over the move under
each code; REVIEW R130 times those branches).  The other targets take
a constant arm as an immediate too, each through its takes-immediate hook
and select printer: ARM64 0 as the zero register, 1, and -1 on 32 or 64
bits, as `csinc`/`csinv` of it where one code decides the condition, else
moved into x16 or x17 (`mir_select_operand`, `mir_emit_arm_select`, which
the `x + 1`, `~x` and `-x` arms share); PowerPC without `isel` any 16-bit
constant, loaded by the branch's copy (`li`), with `isel` 0 (`isel`'s first
source r0 reads as zero, else `li %r0, 0`; an order compare with a constant
is printed against the adjacent constant, `x < c` as `x <= c - 1`, where
that sets the other CR bit for the 0 arms, and for the compare's 0/1 value
(`li 1` and `isel` with r0 as its 0), so fewer `li %r0, 0` remain
(`ppc_isel_zero_gain`, counting a select that would branch instead as
more), and the constant still fits the compare's immediate,
`anvil_mir_cond_adjacent`), and with ISA 3.1
(`ANVIL_FEATURE_PPC_ISA310`, POWER10) 1 or -1 beside a 0 arm as
`setbc`/`setbcr`/`setnbc`/`setnbcr`, printed by `ppc_emit_cr_bit_value`
as a compare's 0/1 value is (`ppc_select_takes_constant`; where the 0 arm
keeps a register, read elsewhere, the 1 or -1 is `isel`'s second source
through `li %r0`, or loaded on the branch path where it would be the
first, which r0 cannot be); SystemZ with
load on condition 2 (`ANVIL_FEATURE_ZARCH_LOADSTORE2`, z13) a 16-bit
constant as `LOCGHI` (`LOCHI` on the S/390 target, whose registers are
32 bits) under the condition after loading or copying the other arm, and
a compare's 0/1 value as `LA` and `LOCGHI`; older models keep the
register. S/370 models have no load on condition.
`x & c` tested against
zero (`anvil_mir_isel_and_test`: its only reader the == 0 or != 0 compare,
whose readers read its flags, the flags kept from the AND on) is a test that
writes no allocated register: x86 `test $c`, ARM64 `tst` (a bitmask
immediate) or, for one bit read by the branch right after, `tbz`/`tbnz`,
PowerPC `andi.`/`andis.` into r0, SystemZ `TMLL`/`TMLH`
(`ANVIL_FEATURE_ZARCH_IMMREL`), m68k `btst` for one bit of a data
register (m68k has no test under a mask of several bits); the compare
prints nothing.  An `== 0` or
`!= 0` compare of a value just computed reads the flags of the instruction
that computed it, across moves whose code keeps them (`print_flags.h`:
x86 and SystemZ arithmetic; the record forms PowerPC `add.`, `and.`... and
ARM64 `adds`, `subs`, `ands` replace the mnemonic when the compare takes
them; the target's `anvil_mir_keeps_flags_fn`, the hook the flag readers
ask, names the moves that do not: a SystemZ reload that extends a byte or halfword, or reaches
its slot through an address added first, sets the condition code; every m68k `move` into a data
register or memory sets N and Z, only `movea` and the FPU's moves leave them).  Before allocation
and before scheduling, `anvil_mir_sink_tested_operations` moves the pure
integer operation computing the tested value (no copy, select or load;
reading no fixed register) down to the compare, past instructions that
neither read its result nor write its operands, call or clobber, when the
target's `anvil_mir_tests_result_fn` (`tests_result` of
`anvil_mir_allocation_t`, given the allocation's `user`) says its printed
form sets the flags the compare reads: add, subtract, and, or and xor on
x86, PowerPC, SystemZ (an immediate's add or subtract only where the
linkage masks the fixed-point overflow, the Linux s390x form: the MVS
linkage's logical forms leave no code for zero alone) and m68k (32-bit,
into a data register), add, subtract and and on ARM64; never a
multiply or a shift, whose latency the scheduler then keeps hidden (the
glue keeps a moved operation by its compare), nor a carry chain's subtract,
which stays after its borrow compare (`operand_fold_regression`
`test_wide_carry_chains`): a loop's step written before the body's
arithmetic (`n -= 2; s = (s ^ y) + (s >> 7); while (n)`) is tested by its
own flags on every target, x86 `subq $2; jne`, PowerPC `addic.`, s390x
`aghi` and `brc`, ARM64 `cbnz` (`condition_flags_regression`
`test_step_moves_to_its_test`), and `t = x & c` computed before an add is
the single `test $c` of the and-test rule above.  ARM64 also prints a select of
`x + 1`, `~x` or `-x` as `csinc`, `csinv` or `csneg`
(`anvil_mir_isel_select_arm`) and `-(a cmp b)` as `csetm`
(`anvil_mir_isel_condition_mask`); x86, PowerPC and SystemZ have no
conditional select that applies an operation to an arm, and no
condition-to-mask instruction for every condition: the unsigned less's
mask through the borrow (x86 `cmp; sbb r, r`, PowerPC `subfc; subfe`) is
open (doc/REVIEW.md P69).
x86's conditions `a` and `be` read CF and ZF, which Intel cores rename
apart, so their `cmov` and `set` take a micro-op more than those of `b` and
`ae`, which read CF alone: an unsigned order that would need them compares
the other way round, or against c + 1 for a constant c below the width's
maximum (x u> c is x u>= c + 1, `cmpl $160; cmovael`; for the maximum c + 1
would wrap to 0), and x u> 0 is x != 0.  The printers also turn
multiplication by a power of two into a shift, and fall through
to the next block instead of jumping to it.  None of this changes the MIR
contract; it is selection inside each backend's printer.  Counter loops
(`anvil_mir_counter_loops`) find an innermost loop whose counter j steps by
one to zero, up (j = j + 1) or down (j = j - 1), in place, its test with
zero (`==` or `!=`) in the step's block after it, with only instructions
between them that neither read nor write j, call or branch, and consumed by
the branch after it. That branch may go back to the header, leave the loop
or stay in it, and the loop may leave elsewhere too (counted loops with
breaks, rotated or not); on a target with a counter register of its own
(PowerPC), a j narrower than the register has its branch leave the loop on
one side, since past zero the register wraps to all ones and j to
2^bits - 1, apart from then on (`count_loop_regression`
`test_counter_test_within_loop`). The loop is a natural loop holding no
other loop, not headed by the entry; every entry into it passes the
counter's one definition outside it
(from the function's entry and from the loop's exits), and between the two
the counter is read only after its definition (`anvil_mir_counter_loops`,
src/backend/common/mir_isel.h). A loop is counted only where the counter
register replaces j's own step, holding what j's readers need: j read
nowhere else in the loop or after it, or, on SystemZ (which counts in j's
register), j counting down. A counter beside a j that keeps its step would
pay its setup (`neg` and `mtctr` on PowerPC) on every entry for at most the
test it saves per iteration, and MachineIR has no trip counts to weigh
that, so such a loop keeps its compare and branch (a break that returns j,
or j addressing the loop's data, `count_loop_regression`
`test_counted_loop_with_breaks`; `bench/ir` kernel `blocks`). An up-counting j
sets the counter from -j (`ANVIL_MIR_COUNTER_INIT`), a down-counting one
from j itself (`ANVIL_MIR_COUNTER_INIT_DOWN`); the branch on the counter
goes where the test would on a nonzero count (`anvil_mir_counter_targets`),
PowerPC printing `bdnz` to that block or `bdz` to the other, whichever does
not come next in the layout, SystemZ, which branches only on a nonzero
count, adding a jump to the other side unless it comes next. A j defined
as the negation of a value of its width (`j = -n`, as runtime unrolling's
copies count) counts that value (`anvil_mir_counter_negated`): PowerPC
moves `n` into CTR, setting j only where something besides the loop reads
it, and SystemZ copies `n` into j's register instead of negating twice.
With a counter register calls clobber (PowerPC), nothing between the
definition and the loop calls or holds another loop, and the loop, wherever
its blocks are laid out, calls (`anvil_mir_isel_calls`) only on cold paths:
such an instruction takes the role `ANVIL_MIR_COUNTER_SAVE`, and PowerPC
keeps CTR in a frame slot across it (`mfctr` and a D-form store before it, a
load and `mtctr` after; the slot sits next to r31's with a frame pointer,
last otherwise, and a function whose slot would still be out of reach counts
no loop in CTR; `bench/ir` kernel `rare`). PowerPC then counts in CTR and
branches with `bdnz` or `bdz` (a counter narrower than the register runs
(-j) mod 2^bits times counting up, j mod 2^bits counting down, or 2^bits
from 0: CTR = ((-j - 1) mod 2^bits) + 1, or ((j - 1) mod 2^bits) + 1),
SystemZ counts in the counter's own register with `BRCT`/`BRCTG` by its
width (`BCT` on S/370 and S/370-XA, which have no relative branches), which
takes no counter narrower than 32 bits (`SYSTEMZ_NARROWEST_COUNTER`). x86
and ARM64 declare no counter branch (`counter_branches` false): x86's
`loop` counts only in ECX or RCX and reaches an 8-bit displacement, and
ARM64 has no decrement-and-branch instruction (its loops branch on the
stepped counter with `cbnz`).

**Shared lowering.** Every lowerer's state begins with `anvil_ir_lower_t`
(`src/backend/common/ir_lower.h`): the function, its MachineIR, the maps
below and the target's hooks and facts: `vreg_for_type` (the register a
type takes), `lower_params` (the parameters by the ABI), `target_instr`
(the instructions whose form is the target's: calls, returns, VA_START,
atomics), `narrowest_operation_bits` (the width narrower operands are
extended to: 32 on ARM64, PowerPC and SystemZ, none on x86),
`displacement_fits` (the displacements an access takes; NULL
for any), `pair_type` (on 32-bit targets, the types that travel as word
pairs), the run-time helper calls of 64-bit operations (`wide`), the
register classes the target's MIR SELECT picks in (`select_classes`) and
those it picks in without a branch only where an FP compare feeds it
(`fp_compare_select_classes`), the pointer width and the stack alignment.  A value is read as one register or
a word pair, high word first (`anvil_ir_value_regs`), and every PHI result
gets its registers before any block is lowered (`anvil_ir_prepare_phis`).
One driver lowers every function (`anvil_ir_lower_function`,
`ir_lower_instr.c`): first the operations the target does not price
become ones it lowers (`anvil_ir_legalize_operations`, in
`src/opt/const_fold.c` beside the select fold that writes the same
expansion: an ABS is `(x ^ s) - s`, IR.md), then the MIR with the function's linkage, CPU features
and CPU model (`anvil_mir_func_set_cpu_model`, for a printer's per-model
tuning), its blocks, the parameters, the PHI registers, then each instruction in
the layout order, annotated with its memory access and call effects.
`anvil_ir_lower_instr` lowers what does not depend on the target: vector
and priced scalar forms (a shift's or rotate's count in a word pair counts
by its low word), word pairs, binary, unary and conversion
operations (a conversion to i1 keeps the low bit; an i1 extended to a byte
is a copy of it, its sign extension that negated; a pointer and an integer
of another width truncate or zero-extend), loads and stores (an i1 as a
byte holding 0 or 1), stack objects, addresses, SELECT, branches and
switches.  On that base the
control flow lowers the same way on every target: an edge into a block with
PHIs carries their values as one parallel copy, in the branching block on an
unconditional branch and in an edge block of its own on a conditional branch
or a switch case (`anvil_ir_lower_branch`, `anvil_ir_lower_cond_branch`,
`anvil_ir_edge_target`); a switch takes the shared compare tree from
`ANVIL_SWITCH_TREE_MIN_CASES` constant cases on a one-register selector and
a chain of compares otherwise, a word-pair selector comparing both words
(`anvil_ir_lower_switch`).  Values lower the same way too
(`anvil_ir_lower_value`): the vreg a value was given, or, materialized at
each use (a register from the first use need not dominate the others; the
MIR passes move constants out of loops), a constant address's base plus its
offset, a constant, a string literal's, a relocated constant's, a
function's or a global's address (through the GOT/TOC where the relocation
model asks, `anvil_ir_mark_symbol`), with the target's `vreg_for_type` hook
and pointer width.  Addresses too: a GEP or struct field address of
constant indices is recorded as a register plus an offset that the accesses
take as their displacement (`anvil_ir_lower_gep`,
`anvil_ir_lower_struct_gep`, `anvil_ir_lower_memory_address`; SystemZ keeps
only the displacements its CPU reaches), a variable index adds its scaled
value at the pointer width (a 64-bit index on a word-pair target by its
low word, `anvil_ir_address_word`; an index `x << c` as wide as a pointer,
in the GEP's block and read by nothing else, scales `x` by the element
size times 2^c where that product is still a pointer-wide value: one
shift instead of two, `anvil_ir_plan_shifted_indices`; a shift in another
block, hoisted out of a loop, stays and is read through a scaled address),
and GPR operands of a binary operation
take its result's width (`anvil_ir_resize`, `anvil_ir_match_operand_sizes`).
Stack objects too (`anvil_ir_lower_alloca`): a frame slot of the IR type's
own size and alignment (`anvil_type_size`, `anvil_type_align`, so a packed
struct is byte aligned) or the ALLOCA's stricter one, at most what the
target states (`anvil_ctx_max_stack_alignment`, the backend's
`max_stack_alignment`): the stack's alignment, which each ABI descriptor
states (`stack_alignment`, what the callers keep at a call), or a page
(`ANVIL_MIR_FRAME_ALIGN_MAX`) where the prologue realigns the frame ("Frame
Realignment" below); a larger one is an error, never a misaligned slot.  A
counted ALLOCA allocates count elements dynamically, the count at the
address width; one aligned beyond the stack's alignment
(`anvil_build_alloca_dyn_aligned`) allocates enough elements more to cover
the distance and rounds the area's address up, in the shared lowering, so
no printer aligns it; and `anvil_ir_lower_stack_extent` turns STACK_SAVE and
STACK_RESTORE into their MIR operations (each printer copies the stack
pointer to or from the register; doc/IR.md, "stack_save / stack_restore").  Globals take their alignment (`anvil_global_alignment`:
the type's or a stricter one) on every target (`anvil_gnu_emit_globals`),
at most the object format's (`anvil_obj_format_t.max_alignment`), at least
the printer's (`anvil_gnu_globals_config_t.min_alignment`: 2 on s390x,
whose `LARL` addresses halfwords), and HLASM at most a doubleword
(`SYSTEMZ_HLASM_MAX_DATA_ALIGN`: `DS 0D`).  The IR-to-MIR operation tables
(`anvil_ir_binary_op`, `anvil_ir_unary_op`, `anvil_ir_cast_op`) and a
call's direct target (`anvil_ir_call_symbol`,
`anvil_sem_callee_func_type`, from the core) are shared too; so are the
compare predicates, for MachineIR (`anvil_mir_op_is_compare` for
integers, `anvil_mir_op_is_any_compare` with FCMP,
`anvil_mir_op_is_unsigned_compare`, in `anvil_machine.h`) and for the IR,
one set in `anvil_internal.h` the passes use too (`anvil_op_is_compare` for
integers, of the same name's meaning, `anvil_op_is_order_compare`,
`anvil_op_is_signed_compare`, `anvil_op_is_unsigned_compare`,
`anvil_op_is_any_compare` with FCMP, `anvil_op_unsigned_order`,
`anvil_op_swapped_compare` and `anvil_op_holds_for_equal`); both rely on the
integer compares staying contiguous from CMP_EQ to CMP_UGE in
`anvil_mir_opcode_t` and `anvil_op_t`. Block labels have one rule
(`anvil_obj_emit_block_label`, x86, ARM64 and PowerPC): the format's local
prefix, `.`, the function name's length and the name, `_`, the block name
made of symbol characters, `_` and the block index; a MachineIR string
literal's label (`anvil_mir_add_string_literal`) is `.L.`, the length and
the name, `_str.` and its index. The length makes both unique across the
module; a digit after `.L.` sets them apart from the printers' other local
labels (`.L<function>_...`, ELFv1's `.L.<function>`, the data string pool
`.Lanvil_global_string_N`). SystemZ numbers its labels.

**Symbol spelling.** A function or global name may hold UTF-8 characters of
U+0080 and above (`anvil_symbol_name_check`: well-formed UTF-8, anywhere in
the name), as front ends of languages with extended identifiers make them.
GNU as and LLVM's assemblers take such a name only in double quotes, as clang
prints it (`"f\303\251":`, `call "f\303\251"`, Mach-O `"_f\303\251"@PAGE`,
COFF `.def "f\303\251";`; GCC prints it raw, which GNU as reads but LLVM's
integrated assembler refuses). The printers write names as they are, and one
pass over the finished text quotes them (`anvil_obj_quote_extended_names`,
through `anvil_obj_finish_text`: the public MIR printers, `anvil_*_emit_mir`,
finish a function's text so, and `anvil_obj_finish_module` a module's, in
which the functions' quoted names pass unchanged; the quoted copy is
allocated through the MachineIR function's `anvil_mir_calloc` or the
context's `anvil_ctx_malloc`, so an injected allocation failure reaches it
and the printer returns an error with no text): each maximal run of
identifier characters (letters, digits, `_`, `.`, `$` but a leading one,
which is an immediate's mark, and the format's `symbol_chars`: COFF's `@` of
a decorated name) that holds a byte of U+0080 and above goes in double
quotes, wherever it stands: the prefix with it (`_` on Darwin and Win32), the
local labels derived from the name (`".L.3f\303\251_entry_0":`, ELFv1's
`".L.f\303\251"`, which stay local), relocation operators outside
(`"f\303\251"@PLT`, `:lo12:"f\303\251"`), quoted text untouched (strings
print such bytes as octal escapes). A name of ASCII characters alone prints
as before. LLVM's PowerPC assembler reads a quoted operand only in
parentheses (`bl "f\303\251"` is an error even in clang's own output), so the
PowerPC target descriptors set `parenthesized_quoted_operands` and their
printers also put a quoted name of an instruction's operand in parentheses
(`bl ("f\303\251")`, `addis 3, 2, ("f\303\251")@toc@ha`), which GNU as reads
too. HLASM renames such a name (doc/MAINFRAME.md, "Names").
`tests/symbol_spelling_regression.c` checks every target, the module, the
function and the MIR printers' text, the decorated i386 Win32 names
(`"_f\303\251@4"`, `"@f\303\251@4"`), the pass on each shape of text and an
allocation failing anywhere in a module's code generation; MCC's
`tests/exec/extended_identifiers_c11.c` runs such symbols on every target of
the execution harness and the qemu corpus.

**Lowering maps.** `src/backend/common/lower_map.c` is the one table every
lowerer keeps of what it made of each IR value or block: a value's virtual
register (`anvil_lower_vreg_put/get`), a constant address as a register plus
a displacement (`anvil_lower_address_put/get`, so accesses take the
displacement), a block's MachineIR block (`anvil_lower_create_blocks`,
`anvil_lower_block_get`), and on word-pair targets a 64-bit value's pair and
a 64-bit constant (`anvil_lower_pair_*`, `anvil_lower_constant_*` in
`wide_mir.h`).  It is keyed by pointer and only looked up, never iterated,
so its hash order never reaches the output. Every hash table of the library
(this map, the literal pool below, the optimizer's, the analyses' and the
allocator's) takes its slots from one mixer, `anvil_hash_mix64`
(`anvil_internal.h`), or from `anvil_hash_bytes` (64-bit FNV-1a) when its
keys are names; HLASM's renamed symbols take their suffix from the latter.

**64-bit integers on 32-bit targets.** `src/backend/common/wide_mir.c` legalizes
64-bit operations into pairs of 32-bit virtual registers with target-independent
MachineIR (carries through unsigned compares, constant shifts inline).  A sum
or difference (`anvil_wide_add_sub`) is the low halves' operation with the
compare its carry or borrow answers (a borrow's compare first, so that the
minuend may end at the subtract), then that compare's extension, its add
(subtract) to the high word and the other high word's, consecutive: the
printers spell them as one add (subtract) setting the carry and one add
(subtract) with carry (`anvil_mir_isel_carry_chain`, above).  A high half
the operands' origins show to be zero is not added, and a negation is 0 - a
through the same rule, its borrow `a.lo u> 0` with the constant on the
right: i386 `negl; adcl $0; negl`, PPC32 `subfic; subfze`.  An operand's
origin is structural (an extension of a 32-bit value, a constant, a select
of such operands) or comes from its value facts: codegen preparation marks
each 64-bit result whose upper half is zero (`upper_half_zero`) or copies
its lower half's sign (`upper_half_sign`).  A constant shift of such an
operand reads its low word alone (`anvil_wide_shift`): `(u64)x << 3` is
`x << 3` and `x >> 29` (arithmetically for a signed origin), a shift right
of a zero-extended pair a shift of its low word with a zero high word, an
arithmetic one of a sign-extended pair an arithmetic shift of the low word
with the high word kept.  A target
supplies one hook, `anvil_wide_target_t.call_helper`, to call the run-time
helpers (multiply, divide, variable shifts, floating conversions) in its
calling convention, and its ABI's helper names (`anvil_runtime_helpers_t`,
`runtime_helpers.h`: libgcc/compiler-rt's `__muldi3`, `__divdi3`... in
`anvil_libgcc_helpers`); x86-32, PPC32 and the 31-bit SystemZ targets use it.
A multiplication needs no helper where the target prices the high word of a
word product as a scalar operation (`ANVIL_OP_UMULH`/`SMULH`: i386 `mull`/
`imull`, PPC32 `mulhwu`/`mulhw`, S/370 and S/390 `MR`): `anvil_wide_multiply` computes the low
word's product, its high word and the two cross products (dropped over a
high half known zero), and the product of two extensions of one kind is one
multiply and its high word.  A compare of pairs is the high words' relation, or where they
are equal the low words' (always unsigned); `anvil_wide_compare_tests`
states it once as tests.  A compare only the conditional branch right after
it reads is not materialized: the shared lowering
(`anvil_ir_pair_branch_compare`, `anvil_ir_lower_pair_branch`) branches on
the high words' inequality, then on the low words' relation (the usual case,
equal high words, takes two compares), or on the high words' relation; each
test's block follows the branch's in the layout.  Elsewhere the compare is
a boolean combined from the three relations (`anvil_wide_compare`).
A CPU without an FPU sets `soft_float` (m68k: 68000, 68010, CPU32, the
ColdFire 5206 and 5208): `vreg_for_type` gives a float a general register
and `pair_type` makes a double a word pair, which travel like integers of
their width through parameters, returns, loads, stores and copies, and
`anvil_ir_lower_soft_float` (`ir_lower_soft_float.c`) lowers the floating
operations, compares, conversions and bitcasts to the run-time routines the
ABI names (`fp_add`... in `anvil_runtime_helpers_t`: libgcc's `__addsf3`,
`__muldf3`, `__ltdf2`, `__fixdfsi`, `__extendsfdf2`...) through
`wide.call_helper`: a compare tests the routine's int result, a conversion
to i1 keeps the low bit of the word the routine returns, FNEG and FABS
flip or clear the sign bit, and a bitcast is a copy.  The same table names
the 32-bit multiply and divide routines of a CPU without those instructions
(`mul32`... `__mulsi3`, `__divsi3`), the `__sync_*_N` routines of one
without a compare-and-swap (`atomic_rmw`, `atomic_cmpxchg`) and libatomic's
`__atomic_*_8` for 8-byte atomics wider than its compare-and-swap
(`atomic_load8`, `atomic_store8`, `atomic_rmw8`, `atomic_cmpxchg8`, memory
orders numbered by `anvil_runtime_atomic_order`).
The lowering of pair operations is shared too
(`src/backend/common/ir_lower_pair.c`): binary operations, shifts by a count
of any width, compares, NEG/NOT, conversions to, from and between pairs (a
truncation to i1 keeps the low bit; a bitcast of a constant stays a
constant, materialized at each use; a bitcast between a 64-bit floating
value and a pair goes through a frame object holding its bytes, the words
in memory order (`anvil_ir_fp_to_words`, `anvil_ir_words_to_fp`, which
ColdFire's double results in d0:d1 use too), as no instruction moves a
floating register into two general ones on those targets), and loads and
stores word by word in the target's byte order, their displacements folded
where the target takes both.  A bitcast between a floating register and a
general one of one width is a MIR BITCAST the printer moves between the
files (SystemZ: doc/MAINFRAME.md).  The target only says which types are pairs (`pair_type`) and how
the helpers are called; calls, returns and parameters stay with each ABI.
SELECT is one lowering for every value (`anvil_ir_lower_select`): per word,
the target's MIR SELECT in the classes it selects in (`select_classes`:
general and FP registers on x86-64; on i386 general registers with CMOVcc
and FP ones with SSE2, whose printer selects them by a mask, a bound or a
branch around one copy; every class on ARM64, PowerPC and SystemZ, whose
printers expand it), a branch to copies otherwise, and always for a whole
vector chosen by one condition.  An FP select with a constant arm whose
condition is no FP compare branches too where the target's FP select needs
one to take no branch (`fp_compare_select_classes`: FP registers on x86,
PowerPC and SystemZ, none on ARM64, whose `fcsel` reads any flags): its
printer would branch around one copy anyway, with the constant, which no
target takes without a register, built ahead of the branch on both paths
(MCC `saxpy` on i386, `rep & 1 ? 0.75f : -0.5f`: one instruction more per
call).

All actively maintained backends now follow the same MachineIR pipeline that
ARM64 established as the reference path: **lower source IR to MachineIR ->
verify target legality -> coalesce copies -> linear-scan register allocation ->
materialize spills -> emit assembly**. ARM64, x86, x86-64, and the PowerPC family
share this contract; the mainframe (S/370 family) backends use the same pipeline
through the `systemz/` family components. The linear-scan allocator and the
copy-coalescing / spill-materialization passes are target-independent and live in
`src/machine/` (`regalloc.c`, `machine_ir.c`). The printers lay their frames
out with the same routines there: frame objects (`anvil_mir_layout_frame_slots`,
at most the ABI's stack alignment, each slot's address aligned: the frame
base is aligned on every target but i386, whose EBP lies 8 bytes above an
aligned boundary, `X86_32_FRAME_BASE_MISALIGN`), spill slots
(`anvil_mir_layout_spill_slots`: whole 8-byte units on x86-64 and ARM64, 4-byte
units on i386, natural alignment on PowerPC and SystemZ, each slot aligned
where it starts) and the outgoing argument area (`anvil_mir_outgoing_stack_bytes`,
each argument rounded up to whole slots of the ABI's width; a sibling call's
arguments go to the incoming area instead). String literals
a function uses go out through `anvil_gnu_emit_mir_strings` (`gnu_data.c`) in
the object format's string section, escaped so the assembler reads back the
same bytes; SystemZ prints them as constants after the function in both
forms (REVIEW R110).

**PowerPC and SystemZ domain organization**

Each family owns lowering, MIR legality, allocation and emission. Target
identity, linkage policy and assembler syntax have explicit owners:

```text
src/backend/ppc/
    ppc_lower.c, ppc_legal.c, ppc_emit.c, ppc_codegen.c, ppc_decimal.c
    ppc_target.c, ppc_internal.h
    targets/ppc32.c, targets/ppc64.c, targets/ppc64le.c
    abi/elf32.c, abi/elfv1.c, abi/elfv2.c

src/backend/systemz/
    systemz_lower.c, systemz_legal.c, systemz_codegen.c
    systemz_target.c, systemz_internal.h
    targets/s370.c, targets/s370_xa.c, targets/s390.c, targets/zarch.c
    abi/mvs_arena_31.c, abi/mvs_arena_64.c, abi/mvs_os.c, abi/elf64.c
    asm/hlasm.c, asm/statement.c, asm/hlasm_data.c, asm/hlasm_names.c, asm/hlasm_dispatch.c, asm/hlasm_decimal.c, asm/gas.c
```

PPC ABI vtables select ELF32, ELFv1 descriptor entries/calls, or ELFv2 global and
local entry conventions. PPC currently emits GAS. The descriptor still supplies
word width, endianness, frame offsets and register pools to common lowering.
A module for a CPU of ISA 2.06 or later starts with `.machine power7` to
`.machine power10` (`ppc_machine_name`, by the features first present at each
level): GNU as otherwise takes no VSX on big-endian or 32-bit targets and
nothing past POWER8 on little-endian ones, and with it rejects instructions
of a later level; LLVM's assembler takes every instruction and the directive.
Earlier CPUs get no directive, so plain GNU as still rejects `isel` for the
e500mc, e5500 and e6500 and, on ppc32, `fcfid`/`fctidz` for the 970 and
POWER4 to POWER6 (doc/REVIEW.md R100).
Vectors live in the AltiVec registers v0 to v31 (vs32 to vs63): the pool is
v2 to v17, which calls change, then v20 to v31, which every PowerPC ELF ABI
preserves (a value live across a call keeps one); v18 and v19 are the vector
spill scratch, v0 and v1 the printer's temporaries. A function that writes
v20 to v31 saves each in its frame with `stxvd2x` at an offset aligned to the
ABI's vector save alignment (`vector_save_alignment`, 16 in every PowerPC
ELF ABI; the CFA is aligned to the stack's 16 bytes), with its CFI (DWARF
register 77 + n, the numbering of ELFv2's table, which GCC, LLVM and
libgcc's unwinder use in every PowerPC ELF ABI), and restores it with
`lxvd2x`. VRSAVE is not maintained,
as LLVM does not on Linux.
On little-endian, vector registers hold the `lxvd2x` lane order, each
doubleword's lanes in memory order but the two doublewords swapped; a lane
widening (`vupkhsb` and the like, big-endian forms) swaps the doublewords
of its result back to that order with `xxpermdi`. Where the widened lanes
need no order, the swap is left out: `anvil_mir_lane_order_free`
(`src/backend/common/mir_isel.h`) marks the widenings whose results reach,
through copies, integer lane-wise operations and dot products, only other
such results and uniform vectors, and end in integer reductions of every
lane, so the lanes all stay in one doubleword-swapped order, each meets its
own partners and the sums are those of the same lanes (the idea of LLVM's
PPCVSXSwapRemoval). A web that also holds a load, a store, an extract, an
FP operation, a call's result, a parameter or any other vector with no
definition in the function keeps its swaps. `dot8`'s loop on POWER8 loses eight
`xxpermdi`, 26 instructions per 32 bytes to 18. Big-endian PowerPC and the
other targets keep the register lane order of memory and print no such
fixup, so they have no use for the fact. A splat of the integer zero clears
the register with `vxor` instead of moving a zero in from a GPR.
With `ANVIL_FEATURE_PPC_PCREL` (POWER10) the ELFv2 ABI ops (`abi/elfv2.c`)
print PC-relative code as the ELFv2 ABI 1.5 defines it: no TOC pointer is
set up at the global entry; a function that calls says `.localentry name,
1` (r2 not preserved: a TOC-based caller reaches it through the linker's
stub that saves r2); a load or store of a symbol not reached through the GOT spells
it in the prefixed form (`plwz reg, sym+off@pcrel`, `pstd`, `plfd`, ...;
`ppc_takes_symbol`, the isel facts' takes-symbol hook, so the address
takes no register; a byte-reversed access, X-form only with no prefixed
form, takes its address in a register), other symbol addresses are `pla
reg, sym@pcrel`, or
`pld reg, sym@got@pcrel` for a symbol another module may define; direct calls
are `bl sym@notoc` with no nop, sibling calls `b sym@notoc` (the linker's stub sets r12 for a callee
that needs its TOC); indirect calls neither save nor reload r2.  The ABI
ops name the features that switch it on (`pc_relative_features`, read by
`ppc_pc_relative`); symbol addresses then never split into high and low
parts.  GNU ld
2.47 and ld.lld 23 link it, statically and into shared objects.  ELFv1
(ppc64) and ppc32 have no PC-relative ABI and keep the TOC or absolute
addresses.

SystemZ descriptors select a linkage vtable and a printer vtable. The family
name groups the S/370 lineage; it does not collapse four ISAs into one target.
The current MVS-oriented arena implementation is not a certified native z/OS
ABI. [SystemZ implementation notes](MAINFRAME.md) distinguish implemented
behavior, IBM manual requirements and outstanding incompatibilities.

To extend these families, put architecture capabilities in `targets/`, linkage
entry/call behavior in `abi/`, and syntax-specific printing in the assembler
component. Wire descriptors and vtables rather than adding architecture tests
to unrelated components or using preprocessor branches. An ABI and printer may
only be paired when their emission contracts are implemented.

The reorganization preserves public backend registration and MIR entry points.
Empty modules and declarations also validate their requested configuration.

**x86 family organization**

`src/backend/x86/` owns both 32-bit x86 and x86-64. The family name does not
imply a pointer width. Each target keeps the parts of lowering and legality
its ABI decides (on the shared lowering and checker) and its own instruction
emission, because their register sets and ABI requirements differ.

```text
src/backend/x86/
    x86_32_internal.h, x86_64_internal.h   Internal mode-specific contracts
    x86_32_helpers.c                       i386 helpers
    x86_32_lower.c, x86_64_lower.c         Source IR to MIR
    x86_32_legal.c, x86_64_legal.c         Legality and allocation bridge
    x86_32_codegen.c, x86_64_codegen.c     Function/module coordination and globals
    targets/
        x86_32.c                         Identity, lifecycle and backend vtable
        x86_64.c                         Identity, lifecycle and capability callbacks
    abi/
        x86_32_abi.c                     cdecl/stdcall/fastcall and symbol decoration
        x86_64_abi.c                     SysV/Darwin/Win64 descriptors and aggregate classification
        x86_64_varargs.c                 Native va_list operations
    asm/
        x86_gas.c, x86_gas.h            What both printers share: their common state
                                        (x86_gas_t, the first member of each, with the
                                        mode's facts and FP-unit hooks), register names,
                                        condition codes, labels, branches, frame
                                        addresses, spills, selects, stack arguments,
                                        loads and stores with their memory operands,
                                        load folding and immediate rules, integer
                                        arithmetic, shifts, compares, copies, moves,
                                        unary operations, extensions, and the
                                        instruction dispatch (x86_gas_emit_instr; each
                                        printer's own forms through target_instr)
        gas32.c                         Allocated MIR to 32-bit GAS/AT&T
        gas64.c                         Allocated MIR to 64-bit GAS/AT&T
```

The existing `anvil_backend_ops_t` vtables retain registration, codegen,
aggregate classification, varargs and capability dispatch. ABI descriptors
supply register pools, call clobbers, argument placement and frame properties.
Changing the family layout adds no architecture/platform preprocessor branches.

32-bit lowering still legalizes wide integers into pairs and implements
cdecl/stdcall/fastcall cleanup. The 64-bit path retains SysV/Darwin/Win64,
atomics, 128-bit floating-point vectors and native variadic cursors. This
organization does not make those 64-bit features available on the 32-bit path.

The public headers `include/anvil/anvil_x86_mir.h` and
`include/anvil/anvil_x86_64_mir.h`, architecture enums and function names are
unchanged. Internal component headers are not public API. The common allocator
remains in `src/machine/` rather than being duplicated into the family.

**Shared GAS data emission**

The GAS backends share data emission through `src/backend/common/gnu_data.h`
and `gnu_data.c`. The header declares the string pool and initializer interface;
the implementation handles integer/FP bit patterns, relocations, nested aggregate
layout, padding and string literals. Each backend chooses its sections and symbol
spelling through the existing callback. HLASM data emission remains in SystemZ.
`anvil_gnu_symbol_spelling` spells a symbol for the assembler: its prefix and
name, in double quotes when the target's `reserved_name` predicate says the
assembler would read the plain name as something else. ARM64 gives
`arm64_register_name` (`w0`, `x1`, `q0`, `sp`, `lr`, ... in any case), so a
function named `w0` is defined as `"w0":` and called as `bl "w0"`; its
printer spells every symbol it references through the same function, and its
global data through `anvil_gnu_globals_config_t.reserved_name`. Darwin's `_`
prefix leaves no register-like name. x86 (AT&T registers start with `%`) and
PowerPC (the printer writes `%r3`, so a bare `r3` is a symbol) have no such
names. m68k gives `m68k_size_suffixed_name`: GNU as reads a last
dot-separated part `b`, `w`, `l` or `s` (any case) as an operand size, so
`tab.w` would address `tab` by an absolute short word and `tab.b` is
refused; MCC names a static local `b` `mcc.static.N.b`, which its printer
writes `"mcc.static.N.b"` in operands, labels and directives.

Every printer, the HLASM ones included, spells the addend that follows a
symbol through `anvil_asm_addend` (`src/backend/common/asm_addend.h`): `g+8`,
`g-4`, nothing for none, in instructions and data alike. An address loaded
from the GOT takes its addend in a separate add instead, through the
printer's add of a known offset, which frame offsets use as well. On
PowerPC that is `ppc_emit_addi_large`: `addi` within 16 signed bits,
`paddi` within 34 on a CPU with prefixed instructions (POWER10), otherwise
`addis` with the high half (rounded up when the low half is
negative) and `addi` with the low half, an offset from -0x80008000 to
0x7fff7fff in two instructions (PPC32 adds modulo 2^32, so every offset), and
through r0 only for a PPC64 offset beyond that pair.  It takes neither register as r0,
which `addi` and `addis` read as zero. On ARM64 it is
`arm64_emit_add_offset`: one `add` or `sub` when the unsigned 12-bit field
holds the magnitude, plain or shifted left 12, two (shifted, then plain)
below 2^24 when building the magnitude would take more than one
instruction, otherwise a negative offset's magnitude built in x16 and
subtracted, or a positive one built and added. x86 adds the addend in one
instruction (`leaq disp(%reg)` on x86-64, `addl $imm` on i386); x86-64
builds an addend past 32 bits in R11, the instruction's printer scratch,
with `movabsq` and adds it. A 32-bit target's addend fits 32 bits: a
constant GEP takes its indices modulo 2^pointer_bits
(`anvil_gep_const_step_offset`) and refuses an addend past the address
width (`reloc_addend_fits_target`, `value.c`).
SystemZ has no GOT addend (its addresses are address constants); its frame
addresses are `LA`, `LAY` with long displacements, or a loaded offset added
(MAINFRAME.md).

`gnu_data.h` and `gnu_data.c` also hold the per-function literal pool
(`anvil_gnu_literal_pool_t`) of the x86-64, i386, ARM64 and PowerPC printers:
constants of 4, 8 or 16 bytes (floating constants, the x86 sign masks, the
limits of FP-to-unsigned conversions), each value once (an open-addressed
index on size and bits finds it), numbered in the order the printer first
asks for it, labelled
`<local prefix><function>_lit<n>` and emitted by size after the function in
the object format's mergeable literal sections (`literal4_section`,
`literal8_section`, `literal16_section` of `anvil_obj_format_t`: ELF
`.rodata.cst4/8/16`, Mach-O `__literal4/8/16`, COFF `.rdata`). Every target
reaches the pool with a 32-bit or wider displacement, so no function size
limits it (an in-text ARM64 pool read by `ldr d0, label` would reach only
1 MiB). `anvil_mir_isel_fp_bits` gives a floating constant's bits at its
size (the low 32 for a single): every printer reads a constant's bits
through it, to test for +0.0 or to fill the pool. The shared lowering puts
the image in the target's format in the immediate (`anvil_fp_format_bits`:
IEEE 754, or HFP for the HLASM printer, which loads it as it is). A floating constant that no instruction builds is read from the
pool: x86-64 `movsd label(%rip)`,
i386 SSE2 the absolute label in position-dependent code (position-independent
code still builds it in the frame: no free register for the GOT pointer; the
x87 unit too), ARM64 `adrp x16, label; ldr d0, [x16, :lo12:label]` (Darwin
`label@PAGE`, `label@PAGEOFF`), PowerPC `addis r11, r2, label@toc@ha;
lfd f1, label@toc@l(r11)` (ppc64), `lis r11, label@ha; lfd f1, label@l(r11)`
(position-dependent ppc32; position-independent ppc32 forms the label's
address as it forms any symbol's). +0.0 takes no memory: `xorps` (x86),
`movi d0, #0` (ARM64), `xxlxor` (PowerPC with VSX; without it, the pool).
ARM64 builds the values `fmov` encodes (±n/16 × 2^e, n in 16..31, e in
-3..4) with `fmov d0, #imm`, and bits one integer instruction builds (100.0,
-0.0, denormals with one 16-bit chunk set) with `mov x16, #bits; fmov d0, x16`
(as many instructions as the pool's `adrp` and `ldr`, no load). SystemZ
keeps its HLASM literals (`LD F2,=X'...'`) in the function's `LTORG`.

Integer constants take no memory on ARM64 and PowerPC. ARM64
(`arm64_imm_steps`) picks the shortest of `movz` or `movn` (whichever starts
from more matching 16-bit chunks) followed by a `movk` per remaining chunk, an
`orr` of a logical (bitmask) immediate, and such an `orr` followed by one
`movk`; `arm64_mov_imm_count` gives the count the spill and hoisting
rules read. PowerPC 64-bit builds a word above `INT32_MAX` that only the low
word of is read as the sign-extended word, `lis`+`ori`, instead of
`li 0`+`oris`+`ori`. The readers of the low word alone are the word forms
(`mullw`, `divw`/`divwu`, `mulhw`/`mulhwu`, `cmpw`/`cmplw`), an extension
that prints an instruction (`extsw`, `clrldi`), a store of a word or less,
and an add, subtract, logical operation, left shift, truncation or copy of a
word whose own result is read so and which the facts do not take as zero
above its width (an elided extension or a record form would read the upper
word); one pass over the function before printing, repeated for the values a
loop carries, marks the rest (`ppc_word_reads_build`, `ppc_operand_reads`).
A doubleword from 0xffff8000 to 0xffffffff is `li` of the word's signed
value and `clrldi` of the upper word (two instructions, not three).

**Example: ARM64 Backend Organization**

The ARM64 backend is the stable reference implementation for the MachineIR path:

```
src/backend/arm64/
├── arm64.c           # Backend lifecycle, module emission, va_* dispatch
├── arm64_internal.h  # Register constants, backend state, ABI descriptor type
├── arm64_helpers.c   # Type size/alignment and register names
├── arm64_mir.c       # Source IR -> MachineIR -> ARM64 assembly
└── abi/
    ├── aapcs64.c     # Rules both ABIs share; descriptor registry
    ├── linux.c       # AAPCS64 with ELF
    └── darwin.c      # Apple's AAPCS64 variant with Mach-O
```

**Key ARM64 Components:**
- **`arm64_mir.c`**: the ARM64 parts of the IR lowering (parameters, calls, returns, VA_START, atomics), MachineIR legality checks, register allocation bridge, spill materialization, and assembly emission. Argument placement, `va_start` and every object-format spelling come from the ABI descriptor.
- **`abi/`**: one `arm64_abi_desc_t` per ABI (`arm64_get_abi_desc()`), holding:
  - argument passing: register counts, the indirect result (x8) and indirect call (x16) registers, aggregate classification and `assign_scalar` / `assign_aggregate`;
  - variadic support: the MachineIR form of `va_start`, its prologue register save and emission, and IR-level `va_arg` / `va_copy`;
  - object format: symbol prefix, module header, string section, function header/footer, symbol addressing and data alignment.

  `aapcs64.c` holds what both share: HFA / small composite / by-reference classification, consecutive register allocation and the stack placement of aggregates.
- **Linux vs Darwin** (checked against clang by `tests/arm64_abi_regression.c`):

  | | Linux (`linux.c`) | Darwin (`darwin.c`) |
  |---|---|---|
  | Named stack arguments | doubleword slots | packed at natural size and alignment |
  | 8/16-bit integer arguments | callee extends | caller extends to 32 bits |
  | 16-byte aligned composites | even x register pair | next x registers |
  | Unnamed arguments | as named | doubleword stack slots only |
  | `va_list` | AAPCS64 cursor over register save areas | pointer into the stack slots |
  | Symbols / sections | ELF, `:lo12:` | `_` prefix, `@PAGE` / `@PAGEOFF`, `__TEXT` |

- **`arm64_internal.h`**: backend state, ARM64 register constants and the ABI descriptor type
- **`arm64_helpers.c`**: target type sizing/alignment helpers and register name tables
- **`arm64.c`**: `arm64_init()`, `arm64_cleanup()`, module/function codegen entry points, and `va_arg` / `va_copy` routed to the context's ABI

ARM64 deliberately has no target `prepare_ir` hook or dormant target peephole
directory. Source-IR transformations run through the generic pass manager;
target-specific work starts at verified MachineIR lowering so observable memory
operations cannot be erased by an untracked backend rewrite.

The x86 and x86-64 backends are no longer direct source-IR emitters: they were
rewritten onto the same MachineIR pipeline as ARM64 and PowerPC. New backend work
should follow ARM64's MachineIR structure.

### Supported Backends

| Backend | Arch enum | Pipeline | ABIs / conventions | Output | Maturity |
|---------|-----------|----------|--------------------|--------|----------|
| x86-64 | `ANVIL_ARCH_X86_64` | MachineIR | SysV (Linux/BSD), Darwin, Win64 | GAS/AT&T | Linux/SysV and Win64 execution-tested; Darwin emit-validated |
| x86 (32-bit) | `ANVIL_ARCH_X86` | MachineIR | cdecl, stdcall, fastcall; ELF/Mach-O/COFF decoration | GAS/AT&T | ELF execution-tested (`as --32` / `gcc -m32`); Mach-O/COFF emit-validated only |
| ARM64 | `ANVIL_ARCH_ARM64` | MachineIR (reference) | AAPCS64 (Linux SysV), Darwin | GAS | Linux execution-tested (qemu-user); Darwin ABI checked against clang and assembled, not executed |
| PPC32 | `ANVIL_ARCH_PPC32` | MachineIR | System V (ELF) | GAS | Lowering/emission regressions; native ABI coverage incomplete |
| PPC64 (ELFv1) | `ANVIL_ARCH_PPC64` | MachineIR | ELFv1 (BE) | GAS | Lowering/emission regressions; native ABI coverage incomplete |
| PPC64LE (ELFv2) | `ANVIL_ARCH_PPC64LE` | MachineIR | ELFv2 (LE) | GAS | Lowering/emission regressions; native ABI coverage incomplete |
| S/370 | `ANVIL_ARCH_S370` | MachineIR | ANVIL's arena (default); the OS linkage of MVS (`ANVIL_ABI_MVS_OS`) | Assembler XF (HLASM's subset) | Assembled by Assembler XF and the OS linkage run under MVS 3.8 with GCCMVS's code and PDPCLIB (`tests/run_tk5.py`) |
| S/370-XA | `ANVIL_ARCH_S370_XA` | MachineIR | ANVIL's arena (default); the OS linkage of MVS | HLASM | Lowering/text regressions (MVS 3.8 cannot run 31-bit code) |
| S/390 | `ANVIL_ARCH_S390` | MachineIR | ANVIL's arena (default); the OS linkage of MVS | HLASM | Lowering/text regressions |
| z/Architecture | `ANVIL_ARCH_ZARCH` | MachineIR | ANVIL's arena (default); the OS linkage of z/OS (F4SA); no XPLINK | HLASM | Lowering/text regressions |
| z/Architecture (`ANVIL_ABI_SYSV`) | `ANVIL_ARCH_ZARCH` | MachineIR | Linux s390x ELF | GAS | Executed under qemu against clang (aggregates and variadic calls without over-aligned members, kernels, MCC corpus) |
| m68k | `ANVIL_ARCH_M68K` | MachineIR | Linux m68k SysV (ELF) | GAS (Motorola syntax) | Linux execution-tested under qemu-user on every CPU model (see "m68k Backend Implementation Notes") |

> **Output syntax:** The x86 backends emit **GAS / AT&T syntax only**.
> Intel/NASM/MASM output is not exposed until an emitter implements it
> completely. ARM64 and PowerPC emit their GAS syntax, m68k GAS's Motorola
> syntax with `%`-prefixed registers; mainframe backends emit IBM HLASM (S/370
> Assembler XF's subset of it), and
> z/Architecture under the Linux s390x ABI the GNU assembler's syntax.

All six MachineIR emitter families implement `i1` as a normalized 0/1 value
with one-byte memory storage. Loads and stores mask the low bit, casts (including
`FPTOUI` to `i1`) normalize explicitly, and comparisons, branches, selects,
PHIs, parameters, and returns use the GPR8 boolean contract. `FCMP` carries one
of the 16 explicit ordered/unordered predicates through MachineIR, as the
outcome set of `mir_cond.h`, read as a value, a branch and a select from the
flags on every target (`condition_flags_regression`). The native x86-64
conformance gate executes every predicate over ordered values, NaNs,
infinities, and signed zero, and the MCC test `condition_flags_c99` runs them
as values, branches and selects against clang on x86, ARM64 and PowerPC;
S/370 HFP and z/Architecture BFP mnemonic/condition-code invariants are
checked separately.

```
┌─────────────────────────────────────────────────────────────────┐
│                          ANVIL IR                                │
│  (Modules, Functions, Blocks, Instructions, Values, Types)      │
└─────────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────────┐
│                      Backend Interface                           │
│                   (anvil_backend_ops_t)                         │
└─────────────────────────────────────────────────────────────────┘
                              │
        ┌─────────────────────┼─────────────────────┐
        ▼                     ▼                     ▼
┌───────────────┐    ┌───────────────┐    ┌───────────────┐
│ x86/x86-64 BE │    │ S/370 Backend │    │ Your Backend  │
│ ARM64 / PPC   │    │  (mainframe)  │    │               │
└───────────────┘    └───────────────┘    └───────────────┘
        │                     │                     │
        ▼ (MachineIR)         ▼ (MachineIR)         ▼
┌───────────────┐    ┌───────────────┐    ┌───────────────┐
│  GAS (AT&T)   │    │    HLASM      │    │  Your ASM     │
│  Assembly     │    │   Assembly    │    │   Format      │
└───────────────┘    └───────────────┘    └───────────────┘
```

### MachineIR Pipeline (shared)

Before lowering, `anvil_module_codegen` prepares the optimized IR for every
backend (`anvil_opt_prepare_codegen`): late loop strength reduction makes
pointer streams; where LICM is enabled and streams were made, the whole LICM
pass runs again (hoisting, address splits and swaps, scalar promotion with
mem2reg and copy propagation), so the streams' first addresses take their
invariant parts before outer loops, and DCE after it
([OPTIMIZATION.md](OPTIMIZATION.md#loop-invariant-code-motion-anvil_pass_licm---o2)),
then an address (GEP) loaded or stored
through in other blocks than its own is recomputed in each of them, an
integer extension of its index and a base GEP only it reads (an address
split in two) along with it, so the per-block address folding below
reaches every access; a base other addresses share stays one register.
Where the CPU runs a shift and a subtract sooner than a multiply
(`anvil_backend_ops_t.shift_subtract_multiplies`, through
`anvil_ctx_shift_subtract_multiplies`: every x86 core, whose `imul` takes
three cycles or more; ARM64; the POWER8 to Power11 cores, while earlier
PowerPC keeps `mulli`, SystemZ `MHI` and m68k its multiply, doc/REVIEW.md
R106), x * (2^k - 1) with k >= 3 becomes (x << k) - x,
and a product read only by an add of a value c that is neither a constant
nor a PHI becomes (c - x) + (x << k): x reaches the sum in two steps, not
three (a hash's `h * 31 + byte`), and ARM64 adds the shift in place
(`sub w10, w10, w0; add w0, w10, w0, lsl #5`).
Where the CPU's select copies one arm and moves the other in from a
register while an add of a constant writes any register in one instruction
(`anvil_backend_ops_t.select_spreads_constant_adds`: x86's `mov`/`cmov` and
`lea`; SystemZ's `LOCGR` or branch around a copy, and `AHIK` from the
distinct-operands facility, z196, or `ALHSIK` under the MVS linkage:
doc/MAINFRAME.md, "The program mask"), x + (c ? k1 : k2) becomes c ? x + k1 :
x + k2 (a subtract adds the negated constants), so no constant occupies a
register: `leal 48(%ecx), %eax; leal 87(%ecx), %edx; cmovgl %edx, %eax`.
ARM64's `csel` and PowerPC's `isel` read both arms in place, so there the
constants stay (hoisted out of loops) and the add follows the select.
An order of x >> k against a constant c compares x itself, against c << k
(x >> k < c, >= c) or (c << k) + 2^k - 1 (<= c, > c), where the compare
holds that constant in the instruction
(`anvil_backend_ops_t.compare_immediate`, through
`anvil_ctx_compare_immediate`): an arithmetic shift in a signed order, a
logical one in either (a signed order of it is the unsigned order of x),
c among the shift's results, the shift read directly or through a bitcast
between integers of one size, when every reader of the shift is such a
compare: the shift goes (`(b >> 4) > 9` alone is `b u> 159`), while a shift
other readers keep would leave x live beside it, a register more for no
gain.
x86 takes any imm32 (sign-extended on 64-bit operands; i386 compares a
64-bit operand's words, each against one), ARM64 a 12-bit value (`cmp` or
`cmn`), PowerPC a signed (`cmpwi`) or unsigned (`cmplwi`) 16-bit one, a
64-bit operand of `ppc32` none; SystemZ a signed halfword (`CHI`) and,
with the extended-immediate facility (z9), any 32-bit value (`CFI`,
`CLFI`) or a sign- or zero-extended word for 64 bits (`CGFI`, `CLGFI`).
Before z9 a 32-bit compare reads other constants from the literal pool, a
memory operand, so there the shift stays.  m68k's `cmp.l` (`cmpi.l` on
ColdFire) takes any 32-bit value, and a 64-bit operand's words each one.
A load whose only reader shortly after is a compare of its width is the
compare's memory operand (`anvil_mir_isel_compare_reads`): on x86 against
a register on either side, or against a constant with the load on the
left (`cmpl $0, (%rdi)`: as many micro-ops as a load and a `test` fused
with the branch, one instruction and one register less; doc/REVIEW.md R98
for indexed addresses), and through an
extension read only by such a compare (`anvil_mir_isel_storage_compare_reader`,
which SystemZ's storage-immediate compares use too; the extension prints
nothing, and SystemZ also requires nothing printed between it and the
compare, `anvil_mir_isel_next_printed`), at the storage's width, where every
stored value compares alike (`anvil_mir_isel_storage_compare`, the rule
SystemZ's storage-immediate forms and the IR's narrowing of extended
compares use, `anvil_narrow_compare_constant`: a zero-extended value orders as
unsigned, a sign-extended one as signed, a constant outside the extended
range keeps the load): `zext(load u8) u> 200` is `cmpb $-55, mem` with
`setae`, `(int)*uchar_ptr < 100` `cmpb $100, mem` with `setb`; SystemZ
`C`/`CL`/`CG`/`CLG` against a register, and against a constant on the right
in a storage-immediate form, the load read as it is or through its
extension (`systemz_fold_compare_immediate`, doc/MAINFRAME.md): `CLI` a byte
on every model, `CHHSI`/`CHSI`/`CGHSI` and `CLHHSI`/`CLFHSI`/`CLGHSI` a
halfword, word or doubleword with the general-instructions extension (z10),
for a base and a 12-bit displacement (`CLIY` 20 bits). On x86 an incoming
stack argument the allocator reloads (`incoming_args_reloadable`) folds the
same way, into a compare or, through `anvil_mir_isel_load_operand`, an
arithmetic operation: `cmpl 36(%esp), %ebx`. ARM64 and PowerPC compare
registers only: they are load/store architectures, whose compares (`cmp`,
`cmpw`/`cmpd`) take a register or an immediate and no memory operand.
An SSE scalar add, subtract, multiply or divide reads a load
`anvil_mir_isel_load_operand` gives it as its memory operand
(`subsd 16(%ecx), %xmm1`) on x86-64 and on i386 with the SSE2 unit
(`fp_memory_operands`: the width limit of the general registers does not
apply to a double); the x87 unit keeps the load.
SystemZ reads an incoming argument through the address its parameter list
holds (loaded from R1's list and masked to the addressing mode). An argument
whose only reader is such a compare or RX operation
(`anvil_mir_isel_storage_compare_reader`, `anvil_mir_isel_compare_reads`,
`anvil_mir_isel_load_operand`) is
read in place: its own register receives that address and the reader names
`0(,Rn)` (`AL R2,0(,R3)`, `C R2,0(,R3)`, `CHSI 0(R2),7`, `CLI 0(R2),7` for a
byte), with no load of the value (`systemz_parameter_in_place`; the
allocatable GPRs, R2 to R10, never include R0, whose base field means no
base). Not an FP argument (an FPR holds no address), nor one whose register
is the result of a reader that is no compare (an operation receives its
other operand there before it reads the storage). Any other
argument's address goes to R14 and its value is loaded.
Last, the preparation makes a sign extension of a value its value facts
prove non-negative a zero extension (never dearer: free after a 32-bit
operation on x86-64, a zero high word for a register pair), marks a
leading or trailing count whose count of zero is never read
(`operand_nonzero`; the proofs in doc/OPTIMIZATION.md), and then a narrow
signed load whose sign no reader observes (`sign_unobserved`), so a load
whose extension became a zero extension loads zero-extended.

Every backend listed above lowers source IR into target MachineIR and then runs
the shared pipeline, one driver for all (`anvil_mir_allocate`,
`src/backend/common/mir_legal.c`); a target's entry point (e.g.
`anvil_x86_64_regalloc_mir`) only fills `anvil_mir_allocation_t` with its
legality check, its clobber and printer-temporary annotations, its
addressing-mode and constant-cost hooks, its registerless-operand marking and
its register pools:

```
verify-legal  ->  call and instruction clobbers  ->
anvil_mir_optimize_before_allocation (in-place sibling arguments,
frame-store forwarding, order_blocks, address constants, local_cse, dead
values, frame offsets, fold_address_arithmetic, hoist_loop_constants,
coalescing,
duplicate_branch_targets, exit-copy sinking, dead pure values)  ->
fold_memory_updates  ->  order_blocks  ->  coalesce_copies  ->  split_early_return
->  tested operations to their compares (anvil_mir_sink_tested_operations)
->  scheduling (anvil_mir_schedule, by the function's model only)  ->  printer scratch
->  frame addresses across calls  ->  verify-legal  ->  registerless operands
and extension copies  ->  hoist materialized constants  ->  merge block
constants  ->  regalloc, splitting around loops, materialize_spills and
held-register reuse (anvil_regalloc_allocate)  ->  block placement
(anvil_mir_place_blocks)  ->  verify-legal  ->  scheduling after allocation
(anvil_mir_schedule_allocated, by an in-order model only)  ->  verify-legal
(when an order changed)
```

- **Legality verification** (`anvil_<arch>_verify_mir_legal`): one checker for
  every target (`anvil_mir_verify_legal`) fed the target's facts in
  `anvil_mir_legal_target_t`: the widths each register class holds and its
  physical register count, the pointer width, the widths of vectors held in
  the FP class (`fp_vector_widths`, `ANVIL_MIR_WIDTH` bits up to 512),
  the alignment of stack-argument offsets, the classes SELECT picks in, the
  CPU's SCALAR and VECTOR forms (the vector ISA tables, `vector_isa.h`: a
  row names its operation, lane width and kind, operand shape, features,
  cost, mnemonic and the vector widths its form covers, `widths` in
  `ANVIL_MIR_WIDTH` bits, 0 on rows for single values; the 128-bit rows say
  `V128`, wider forms add rows of their own; a VECTOR instruction's width is
  its widest operand's, and the cost hook's the vector type's size), and one hook for
  what only the target knows (its ABI registers in calls through
  `anvil_mir_legal_call`, VA_START, its call-result and return pseudos, its
  indexed address forms, SystemZ's displacement range and call bundles). It
  runs before coalescing, after it, and once more after spill insertion,
  when the MachineIR verifier also checks the allocation itself
  (`anvil_mir_verify_registers`, `verify_alloc.c`): following each block,
  every read of a value in a register must find it there (no other value's
  write, call clobber, call keeping only the low bits of a wider value, or
  printer scratch in between; a copy, truncation or
  extension view in its operand's register keeps the contents), and every
  value live out of a block must still be in its register at the end. The
  walk of register contents is one (`anvil_mir_register_walk_t`), shared
  with the held-register reuse below.
- **Block placement** (`anvil_mir_place_blocks`, after allocation, which it
  keeps: only block numbers change, and the instructions are sorted by block
  again): chains of blocks joined along their heaviest edges, a chain's tail
  to another's head. An edge weighs its block's weight times the branch's
  probability (`anvil_frequency_scale`). A block's weight is its frequency
  (`anvil_mir_block_frequencies`), except that a conditional branch going
  either way as often (no probability known, or exactly one half) passes
  its block's whole weight down both edges and a block weighs its
  heaviest entry rather than their sum: blocks only coin flips tell apart
  weigh the same. Such a branch also keeps the order it has: only its edge
  to the next block may join. Among equal edges, one falling
  through in the incoming order first, so ties keep that order too; then
  the one to a block with fewer entries, the branches naming the block where the edge arrives
  (`anvil_mir_block_forwards`: past the blocks the printers skip, a jump
  and copies within one register), so a triangle's middle block falls into
  its join; then one from a printed block before one from a skipped block;
  then block order. An edge back to a loop's header joins only from a block
  that has no other successor: a conditional latch stays under the header,
  at the bottom of the loop's chain, and branches back. Edges within a loop,
  or outside every loop, join first. Then the edges leaving loops, the
  innermost loops' first, each from the tail of the chain holding its
  loop's header, so an exit never splits a loop; a block of the loop that
  joined no chain (a diamond's second arm) stays a chain of its own, placed
  in its head's order, and jumps back. A rarely run block (cold, which the IR lowering marks from
  `anvil_branch_cold_blocks`, or at most 1 / `ANVIL_FREQ_COLD_RATIO` as
  frequent as the entry) and one that is not never join: either would carry
  the other to its chain's place. The blocks before the frame block
  (`anvil_mir_split_early_return`) keep their place, the frame block's chain
  comes next, then the other chains in their heads' order, the rarely run
  ones last. A block that falls into the next one (no branch or return at
  its end), or an empty block something branches to, leaves the function
  as it is. A joined chain keeps the label of
  the larger one, so placement takes O(n log n) relabelling. The printers'
  fall-through choice (`anvil_mir_cond_branch_plan`) then makes the likely
  successor the one falling through; branch relaxation (`branch_reach.c`)
  measures the text as printed and counts the padding of each `.p2align` at
  its most.
- **Loop alignment**: the CPU model's preference, `anvil_ctx_loop_alignment`:
  the architecture's `loop_align` (`anvil_arch_info_t`: 16 bytes on x86,
  x86-64, ARM64, PowerPC 64 and 64LE; none on PowerPC 32 and the SystemZ
  family) unless the model's row in `loop_alignment_table`
  (`src/core/cpu_table.c`) says otherwise; a 64-bit PowerPC model keeps its
  architecture's in 32-bit code. Values as LLVM gives them: the little ARM
  cores (Cortex-A53, A55, A57, A72, A73, A75, A510, A520) 16 bytes padding at
  most 8, the big ones (A76 and later, the X cores, Neoverse) 32 padding at
  most 16, Ampere1 64, Apple and Oryon none; the e500mc 16. ARM64's
  generic model keeps 16 (LLVM aligns no loop there), as before. The PowerPC
  32-bit cores before the e500mc (601 to 7450, 440, 476) align none, as in
  LLVM; SystemZ none (LLVM aligns functions only, and HLASM's printer has
  no such directive). The aligned block is a hot loop's first printed block
  (`anvil_mir_loop_header_blocks`), and only where the block printed before
  falls into it at most a fifth as often as it runs, by the block
  frequencies (`anvil_mir_block_frequencies`; the rule LLVM's
  `MachineBlockPlacement::alignBlocks` applies): the padding runs on every
  fall-in. The model decides only the size, never whether a loop is
  aligned.
- **Frame-store forwarding** (`mir_forward_frame_stores`): a frame slot is
  private when every address of it is a FRAME_ADDR whose value only plain
  loads and stores (not indexed, volatile, byte-reversed or widening) take
  as their base, and no other instruction names the slot.  In a block, a
  load from a private slot of the bytes a store there wrote, of the same
  width, with no store to those bytes and no redefinition of the stored
  value between them, becomes a copy of that value (a BITCAST when one is a
  general and the other a floating register; every printer moves a BITCAST
  between the register files: x86-64, i386 with SSE2 and ARM64 directly,
  i386 x87 through the floating value's memory home, PowerPC by direct
  moves where the CPU has them and through a frame slot otherwise, SystemZ
  through the frame's floating temporary).  A private slot no
  load reads then loses its stores and its bytes (size 0).  The by-value
  aggregates moved in registers leave their frame objects this way.  The
  pass walks the instructions once, the stores it knows reset where a
  block's run of instructions begins.  It does nothing in a function that
  keeps its frame memory (`anvil_mir_func_set_keep_frame_memory`), which
  the shared lowering driver sets below `ANVIL_OPT_BASIC`: unoptimized code
  keeps each variable in its memory, where its debug information places it,
  and runs no codegen preparation, so it has no part copies to forward.
- **Branch-target duplication** (`anvil_mir_duplicate_branch_targets`): a jump
  to a small test block (pure instructions and a conditional branch) becomes a
  copy of it, keeping one incoming edge, so top-tested loops branch back from
  their latch.
- **Address constants** (`mir_distribute_address_constants`, first, where
  the target has an address hook): an address `(inner + c) + x` read only
  by loads and stores in its block, whose indexed form does not take c as
  its displacement but whose plain base + displacement form does (the hook
  asked with scale 0), becomes `inner + x` and each access adds c to its
  displacement, so neighbouring accesses (`a[i]`, `a[i + 1]`) compute one
  address and differ in their displacements (ARM64 `[x9, #4]`, PowerPC
  `4(r11)`). A 32-bit index an access extends in its indexed form keeps
  that form (ARM64 `sxtw`), and vector accesses with only the indexed form
  (PowerPC VSX) keep it.
- **Local value numbering** (`anvil_mir_local_cse`): a repeated pure integer
  computation in a block becomes a copy of the first, and later readers of
  that copy read the first value (both defined once, same class and size,
  neither fixed nor live in), so the copy dies (`mir_remove_dead_values`
  runs next); an extension or truncation of a constant known in the block
  becomes a MOV of the converted constant (an immediate again for its
  users).
- **Frame offsets** (`mir_fold_frame_offsets`): an add or subtract of a
  constant to a frame slot's address (`FRAME_ADDR`, perhaps with an addend
  already) becomes a `FRAME_ADDR` whose immediate is the sum (twice the
  frame's slots and the sum within 32 bits, room for the spills and saves
  the printers add to the slot's offset), and the slot's own address goes
  once nothing else reads it. Every printer adds that immediate where it
  computes the address (x86 `lea`, ARM64 `arm64_emit_add_offset`, PowerPC
  `ppc_emit_frame_slot_address`, SystemZ `LA`/`LAY`) and where an access
  spells it (the isel facts' `anvil_mir_isel_frame_address`), so `&a[7]`
  is one instruction. A slot
  address other values also read is taken into a new `FRAME_ADDR` only
  while twice the frame's slots and the offset stay within the target's
  frame reach (`anvil_mir_func_set_frame_reach`, `frame_reach` in
  `anvil_mir_allocation_t`: lea's 32 bits, ARM64's 12-bit add field,
  PowerPC's 16 bits, SystemZ's `LA` or `LAY` displacement); past it each
  address would rebuild its far offset. ARM64 pairs neighbouring accesses
  through the frame base (`ldp`/`stp` at `[x29, #-off]`).
- **Loops** (`anvil_mir_loops_build`, `src/machine/liveness.c`): the
  natural loops of the block graph, by the analysis the IR uses
  (`anvil_graph_loop_analysis` over `anvil_graph_t`, with dominators from the
  one Cooper-Harvey-Kennedy implementation `anvil_graph_dominators`): a header
  and every block that reaches a branch back to it from a block it dominates
  without passing it, wherever the blocks are laid out (a cold path placed
  after the loop and jumping back into it belongs to it; an exit path laid
  out between the header and a latch does not). A loop is hot when some latch
  is not cold. Loop alignment (`anvil_mir_loop_header_blocks`: the
  printers emit the `.p2align` of `anvil_mir_layout_print_alignment` before a
  hot loop's first printed block in the final order, its header or the
  latch placement put above it, unless the block before falls into it more
  than a fifth as often as it runs, to the bytes and padding limit the
  function's CPU model asks for, `anvil_mir_func_set_loop_alignment`,
  below), the
  spill use weights (8 per hot loop around a use, up to three), constant and
  invariant hoisting (out of the innermost hot loop, not headed by the
  entry, into the header's reachable predecessors outside the loop, which
  run before any of its blocks; an invariant only when no block of the loop
  defines its operands, nor the compare the copy goes ahead of), splitting
  around loops and the counter loops all take loops from it. Backends reach
  the loops and their block graph through `anvil_mir_natural_loops_create`.
- **Constant hoisting** (`anvil_mir_hoist_loop_constants`): the MOV of a
  constant the target calls expensive (`anvil_mir_expensive_constant_fn`:
  more than one instruction; immediates on x86 never are) leaves the hot
  loops that contain it for their outside predecessors, ahead of a compare
  feeding their branch. After the registerless marking (below), every backend also
  runs `anvil_mir_hoist_materialized_constants`: any constant or symbol
  address still printed into a register (a switch table's base, say), and
  any pure integer operation of values defined only outside the loop or by
  earlier instructions leaving it in the same round (a base plus a constant
  that leaves), leaves its innermost hot loop the same way (equal values merged,
  by the rule the block merge below uses); a frame slot's address only from
  a loop without a call, an instruction that changes general registers it
  does not define as the printer annotations leave them
  (`mir_changes_general_registers`, the definition the recomputation below
  uses too: an i386 division, which changes EDX:EAX, counts); in other
  loops it is recomputed. SystemZ calls change none, so there it leaves
  every loop. Then
  `anvil_mir_merge_block_constants`: a constant materialized
  again later in its block, with no call or clobber between and not read by
  a copy (copying a register costs what loading the constant does), reads
  the first register that holds it; symbol and frame slot addresses alike. Pure values
  nothing reads (a call's unused result copied out of its register, a
  select whose result went unused, as a 64-bit select's high word
  on a 32-bit target when only its low word is multiplied) go before
  allocation (`mir_remove_dead_values`), and so do reads nothing reads
  that cannot fault: an incoming stack argument, a plain load within a
  frame slot through its one FRAME_ADDR (a by-value argument's part the
  body never reads); FP adds, subtractions and multiplications of a
  function whose IR reads the FP environment or computes in hexadecimal FP
  stay (`anvil_mir_func_set_fp_environment_kept`, set by lowering, read by
  `anvil_mir_func_fp_environment_kept`): their flags or traps are
  observable.  For the same reason a planned FP select whose arms share a
  register, a copy, leaves its compare to print there (`anvil_mir_fp_select`).
  Earlier, before local CSE, an operation with its identity constant
  (`x | 0`, `x ^ 0`, `x + 0`, `x - 0`, a shift by 0, `x & ~0`; either
  operand where it commutes) becomes a copy of x, and `x & 0`, `x | ~0` and
  a shift of 0 the constant (`mir_identities_to_copies`, in instruction
  order, so a constant one fold makes feeds the next): a word-pair lowering
  makes them from the constant word of an extension, a mask or a shift by a
  word (`(u64)x << k` or `(u64)x >> k` on a 32-bit target is the shifts of x
  alone).
- **Frame addresses across calls** (`anvil_mir_materialize_frame_addresses`,
  after the printer annotations, before the registerless marking): a frame
  slot's address (one FRAME_ADDR, not fixed) live across a call (as the
  hoisting above defines it) would need a register the calls preserve,
  saved and restored by the
  function, or a spill slot; instead each instruction reading it gets its
  own FRAME_ADDR right before it, and the first goes. The block merge and
  the loop hoisting above share it again where no call comes between, and
  a target that takes the address in place (below) prints no instruction
  for it at all: `leaq -4(%rbp), %rdi` before each call and `movl -4(%rbp),
  %eax` after the last on x86-64, `sub x0, x29, #4` and `ldur w0, [x29,
  #-4]` on ARM64, `addi %r3, %r1, 44` and `lwz %r3, 44(%r1)` on PowerPC.
  SystemZ calls change no allocatable register (the callee saves them all),
  so nothing there is live across one.
- **Instruction scheduling** (`anvil_mir_schedule`, `src/machine/schedule.c`,
  through `mir_schedule` in the driver): one list scheduler for every
  target, run only when the function carries a scheduling model
  (`anvil_mir_func_set_sched_model`; lowering sets it from
  `anvil_ctx_schedule_model`, see "Scheduling models" above). Compares are
  sunk to their readers first (`anvil_mir_sink_compares`). A region is a
  run of one block's instructions between barriers: calls and their
  pseudos (stack arguments, which SystemZ's parameter list wants in one
  run up to the call, and results), incoming stack arguments (read through
  whatever addresses the incoming area: on SystemZ R1, the parameter list's
  address, which holds it on entry only and which the HLASM printer then
  takes as a temporary), returns, branches, VA_START, atomics, dynamic
  allocation and the stack pointer's save and restore (STACK_SAVE,
  STACK_RESTORE: an access to a block the restore releases must stay
  before it, as no ABI here has a red zone), KEEPALIVE, decimal sequences, spill code, copies (where a
  copy stands decides which values the allocator joins), anything with
  clobbers or scratch registers (lowering's; the printers' are annotated
  after scheduling), anything reading or writing a fixed register or with
  a fixed result or operand register; at most 256 instructions. Its
  dependence graph has the register edges (a use after its definition at
  the producer's latency; a redefinition after the reads and the
  definition before it; and an instruction after every earlier reader of
  its operands and of the value it overwrites, a reader of a copy or
  extension of one included, so that a result can still take the register
  of an operand dying there and no loop-carried value outlives its next
  definition), the memory edges (every store against every
  earlier access and every access against an earlier store, a load after
  a store at the store's latency, unless both carry locations the
  function's rule tells apart; volatile accesses keep their order with
  every access; an access a loop rotation copies
  (`anvil_mir_duplicate_branch_targets`) loses its location, since the
  copy runs where the loop has moved on),
  and the flag edges: for a compare with several flag readers
  (`anvil_mir_flag_readers_last`), each instruction the target's
  `keeps_flags` hook (in `anvil_mir_allocation_t`) does not keep stays on
  its side of the compare, of the last reader and of each reader between.
  The lowering gives the MIR accesses of an IR load or store the IR
  address and size (`anvil_mir_set_instr_memory_location`) when its
  lowering made plain accesses of that kind alone, and the rule
  (`anvil_mir_func_set_memory_disjoint`) is `anvil_memory_alias` saying
  `ANVIL_ALIAS_NO`. Glued instructions (`anvil_mir_isel_schedule_glue`)
  move as one node, the range between a value and its fold's reader
  included: carry chains and steps, conditions added or masked, a compare
  and its single reader within `ANVIL_MIR_ISEL_FOLD_WINDOW`, a value and a
  compare reading it after nothing but copies and constants (the printers'
  record forms and flags reuse), a value and the copy that is its only
  reader, a mask read by a compare, and the target's folds (`schedule_folds`, `ANVIL_MIR_GLUE_*`): x86 a load into
  its reader (memory operands); ARM64 extending loads, shifted and
  extended operands, multiply-adds, bitfield pairs, select arms, `ldp`/`stp`
  pairs (past constants between them, the address one vreg or one
  symbol's or frame slot's) and pre- and post-indexed accesses; PowerPC
  multiply-adds, rotate-and-mask chains (multiplies by a power of two
  among them) and update forms; SystemZ loads into their readers,
  widenings and rotate-and-mask chains. A constant
  (`anvil_mir_instr_recomputable`) moves with the instruction after it,
  where the later hoisting, merging and immediate folds expect it. A
  barrier glued to an instruction fixes it too. The list scheduler simulates the model's
  in-order issue (issue width, units per kind, a unit busy for an
  unpipelined operation's occupancy) and places, at each step, the first
  ready node in source order unless another ready node issues sooner, the
  longest latency path to the region's end deciding among those. A class's
  live values may rise up to the pool registers the function writes
  without saving them (`unsaved_registers` in `anvil_mir_allocation_t`,
  from each ABI's call clobbers; on SystemZ every register, the prologue
  saving all general registers and no floating one) and one short of the
  class's pool (room for a reload), or to the source order's peak where
  that is higher; a node that would pass the limit waits. A region whose
  source order already needs more registers than the pool keeps that
  order: the allocator spills there, and another order only moves the
  spills. A region keeps its new order only when the model counts fewer
  cycles for it and no class's peak passes the limit;
  otherwise, and for every function without a model, the order stays as
  lowered. Ties go to the earlier instruction, so the order is
  deterministic. The values live past each region come from one backward
  walk through its block, the regions taken from the last. Every region's order is decided before any is committed,
  and a failed allocation (`anvil_mir_calloc`, `anvil_mir_realloc`, the
  driver's glue included) leaves the function as it was. Those two fail on
  the function's own countdown (`anvil_mir_test_fail_alloc_after`) or on
  the context's, which the lowering shares with the function
  (`anvil_mir_func_share_alloc_fail`), so `anvil_test_fail_alloc_after`
  reaches the MachineIR passes that allocate through them. A function
  lowered from IR (the targets' `*_lower_func_to_mir`) therefore holds a
  pointer into its context and is destroyed before it. Such a failure
  records no error in the context; code generation returns
  `ANVIL_ERR_CODEGEN`.
  `anvil_mir_block_cycles` gives the model's count for a block in its
  current order (the static measure of doc/REVIEW.md R161).
- **Scheduling after allocation** (`anvil_mir_schedule_allocated`, the
  same scheduler through `mir_schedule_allocated` in the driver, after the
  allocation has verified): only for an in-order model, where a reload, a
  copy or a value the pre-allocation order could not move (spill code and
  copies did not exist or were barriers then) still stalls next to its
  reader. The dependences are those of the allocated code: each operand
  reads its register and the register sharing its storage
  (`anvil_mir_register_alias`), each result writes its register, each
  clobber or printer scratch register (`anvil_mir_instr_destroys`) is
  written, and the values themselves keep their order too (an immediate
  in no register is still defined before it is read); a spill load or
  store touches its slot alone (no other access reaches a spill slot, and
  two slots never overlap); memory and flags as before allocation. Copies
  and spill code move; calls and their pseudos, returns, branches,
  atomics and the rest stay barriers, and so does any instruction with
  clobbers or a fixed result or operand register, or reading or writing a
  value outside the registers the printer writes only where an
  instruction declares it (`declared` in `anvil_mir_schedule_target_t`:
  the allocation pools and the spill scratch with
  `printer_declares_writes`; a printer's own temporaries live and die
  inside one instruction). The glue is recomputed over the allocated
  order. No pressure limit applies; a region keeps its new order only
  when the model counts fewer cycles, and when a region took a new order
  (the pass's `changed`) the allocation is verified again
  (`anvil_mir_verify_registers` through the target's check) before
  printing, and the MachineIR dump (`anvil_ctx_set_mir_dump`) marks the
  function `; scheduled after allocation`.
- **Flag-reader gathering** (`anvil_mir_gather_flag_readers`, called by
  each printer before the registerless marking with its
  `anvil_mir_keeps_flags_fn`): each instruction between a compare and its
  last BR_COND or SELECT reader that changes the flags moves before the
  compare with the values in that span it reads (a compare with its
  readers), or after the last reader (not a branch) with the instructions
  in the span that read it; pure operations, compares and selects that
  clobber nothing and define no fixed register move, one reading a fixed
  register only before the compare (sinking it would stretch that
  register's live range), all of them or none, so that every reader reads
  the compare's flags.
- **Registerless marking** (`anvil_mir_isel_mark_registerless`, called by
  each printer right before allocation with its own immediate rules, which
  may read the constants already known): constants every reader takes as
  an immediate and compares (integer or FP) only the next branch or select
  reads (`anvil_mir_sink_compares` first; every printer branches or selects
  on their flags) get a nominal register the allocator never reserves;
  printers fail rather than write one, and read such a constant's value
  with `anvil_mir_isel_unheld_constant` (below). A compare a select reads takes no
  register at the point where the select's arms are live (i386 hex: the
  counter, the hash, the byte and both digits then fit the seven
  registers). The allocation that retries with selects apart from their
  compares (below) gives those compares their registers back
  (`anvil_mir_unbundle_selects`). A stored
  constant needs none where the target stores it directly: x86 `mov $imm`,
  ARM64 a zero through `wzr`/`xzr` (paired as `stp` too: the pairing looks
  past constants that print nothing, `anvil_mir_isel_next_printed`), SystemZ
  `MVI` (a byte, every model) and `MVHHI`/`MVHI`/`MVGHI` (a sign-extended
  halfword, general-instructions extension), going through R1 when the
  address has an index or a displacement the form does not reach. PowerPC
  has no store of an immediate and no zero register (`r0` reads as zero
  only as a base), so its stored constants stay in registers. A value the
  allocation adds afterwards (a constant rematerialized for a spill) is never
  marked, yet its MOV prints nothing when every reader takes it in place
  (`anvil_mir_isel_materialize`): readers that choose the in-place form ask
  `anvil_mir_isel_in_place` (registerless, or not materialized), not the
  mark alone, and `anvil_mir_isel_unheld_constant` (the stores and the
  constant-arm selects) is that test with the constant. An address
  can be spelled in place too: the isel facts know a frame slot's address
  as they know a symbol's (`anvil_mir_isel_frame_address`), and the
  target's address hook (the `takes_symbol` argument, symbol NULL for a
  frame slot, with the alignment the address is known to have) says which
  loads and stores take it as their base. x86 does
  (`x86_gas_takes_address`): a local's elements are `disp(%esp)`/
  `disp(%rbp)` operands and a global's `sym+disp` (i386 position-dependent)
  or `sym+disp(%rip)` (x86-64, no index), with no `lea`. ARM64 and PowerPC
  take a frame slot's address as the base of a plain (not indexed) access
  (`anvil_mir_isel_takes_frame_base`, their shared hook): `[x29, #-off]`
  (`ldp`/`stp` for two neighbours, `mir_emit_pair` with its frame base;
  `ldur`/`stur` below zero; past the immediate forms through x16, its
  address from `arm64_emit_add_offset`, as any large displacement),
  `off(%r31)` or `off(%r1)` (past 16 bits through r0; a byte-reversed
  access, X-form only, through r0 unless the displacement is 0); such an
  access takes neither a pair, a post-index nor an update form.
  They build a global's address in two parts, a high part (`adrp`; `addis`
  on the TOC pointer or `lis`) and a low part (`add ..., :lo12:`;
  `addi ...@toc@l` or `@l`). When every use of the address is a plain
  access (base, no index) at one symbol offset whose form takes the low
  part as its displacement, the low part goes into the access and only the
  high part is printed (`anvil_mir_isel_low_parts_build`,
  `anvil_mir_isel_low_part`; the target's hook decides the forms: ARM64
  needs the address aligned to the access size, its scaled offset;
  PowerPC's DS forms `ld`/`std`/`lwa` a multiple of 4
  (`ppc_form_encodes_multiple`, the rule the printer's own displacements
  and update forms follow), its X-only forms and byte-reversed accesses
  never, and ppc32 only in position-dependent code; PC-relative ELFv2 code
  on POWER10 takes the symbol in place instead, above). SystemZ keeps frame
  addresses in registers: its displacements are 12 or 20 bits and its calls
  cost a held address nothing (above). With the general-instructions
  extension (z10) it takes a global in place (`systemz_takes_symbol`): 16-,
  32- and 64-bit general-register loads and stores with no index become
  `LRL`, `LGRL`, `LGFRL`, `LLGFRL`, `LHRL`, `LGHRL`, `LLHRL`, `LLGHRL`,
  `STRL`, `STGRL`, `STHRL` when the address is a multiple of the access
  size (the forms' specification exception otherwise); a byte-reversed
  access (`LRV`, `STRV`: no relative-long form) keeps `LARL`. A global's
  alignment reaches the facts from the IR
  (`anvil_mir_set_instr_symbol_align` on its SYMBOL_ADDR, from
  `anvil_global_alignment`), combined with the displacement
  (`anvil_mir_isel_address_align`).
  The same marking asks the printer which extensions it prints as copies
  (the `extension_copy` hook, given the operand and both values' facts, the
  very rule each printer's extension emitter follows:
  `x86_gas_extension_copies`, `mir_extension_copies`,
  `ppc_extension_copies`, `systemz_extension_copies`), a source a load or
  the ABI already extended (`anvil_mir_isel_already_extended`), and records
  it on the instruction (`anvil_mir_set_instr_prints_copy`): the allocator
  then hints both sides into one register, as for a copy (`lwa %r3, 12(%r3)`
  with no `mr` after it).
- **Address folding** (`anvil_mir_fold_address_arithmetic`): `ADD(base,
  index * 1|2|4|8)` (the index scaled by a multiply, a shift, or added to
  itself, `x + x` being how the IR spells `2 * x`) feeding loads/stores
  becomes an indexed access
  (`index_scale` on LOAD/STORE) when the target's hook accepts the form:
  x86 `disp(base,index,scale)` (both widths, `x86_address.h`), ARM64
  `[base, index, lsl #log2(size)]` (a 32-bit index extended in place:
  `sxtw`/`uxtw`, `index_extend`), PowerPC X-form, SystemZ `D(X,B)`. Targets without the hook never see indexed accesses. A base that is another value plus a constant, read only there, gives
  the constant to the displacement where the indexed form takes one (x86,
  SystemZ; the ARM64 and PowerPC indexed forms take none). An access
  through a copy of the address (CSE merged the arithmetic of `out[2 * i]`
  and `out[2 * i + 1]`) counts as an access of what it copies, and the copy
  goes with the arithmetic; an address that adds a constant and is shared
  (by several accesses, directly or through copies) keeps it where the
  accesses take it as their own displacement (they displace the register;
  an index holding the constant would cost a register and SystemZ's
  `MVHI`). A value defined once is never redefined, so it is read at the
  access wherever it was computed. An
  address folds into all of its accesses or none: one whose displacement
  the indexed form cannot take (ARM64, PowerPC) keeps the arithmetic, and
  folding the others would only keep base and index live beside it.
- **Memory updates** (`anvil_mir_fold_memory_updates`, after the address
  folding): a store of `load OP other` to the load's own address, `OP` one
  of add, subtract (the load on the left), and, or, xor, becomes one STORE
  that updates memory (`memory_update` names the operation, `uses[0]` is
  `other`). The load and the operation must be in the store's block, read
  only there, with nothing between the load and the store that writes memory
  (`anvil_mir_op_writes_memory`) or redefines the address's registers, and
  nothing after the operation that redefines `other`; volatile and
  byte-reversed accesses stay as they are. A narrow update computed wide (C's
  promotions: an extended narrow load, the operation, a truncation) is the
  narrow operation on the operands' low bits: the truncation then narrows
  `other` (or becomes the narrow constant), or reads the value `other` only
  extends when that value is at least as wide as the update. The target's hook
  (`anvil_mir_allocation_t.memory_update`, `anvil_mir_memory_update_t`: the
  operation, the width, a constant operand, an index, the displacement)
  says whether it has the form; a memory update sets the flags, so no
  flags-keeping predicate counts it as a store
  (`anvil_mir_isel_leaves_explicit_flags`, the printers' `keeps_flags`).

  | Target | Forms |
  | --- | --- |
  | x86-64, i386 | `add`, `sub`, `and`, `or`, `xor` at every width, a register or an immediate, every address form; no `inc`/`dec` |
  | SystemZ (S/370 on) | `NI`/`OI`/`XI` a byte with a constant (`NIY`/`OIY`/`XIY` with long displacements); base and displacement only |
  | SystemZ (z10 on) | also `ALSI`/`ALGSI`, a word or doubleword plus a signed byte; logical adds, never `ASI`/`AGSI` (doc/MAINFRAME.md) |
  | ARM64, PowerPC | none: load/store architectures (ARM64's `STADD` is an atomic, not a plain update); the legality checks reject a memory update |
- **Call clobbers**: every CALL (and every instruction the printer expands into
  a helper call) carries the ABI's caller-saved set as a per-instruction
  clobber mask; the allocator keeps values that cross it out of those
  registers. The sets live in ABI data: `call_gpr_clobbers` /
  `call_fpr_clobbers` in the x86-64 ABI and i386 convention descriptors and
  the PowerPC ABI ops, the AAPCS64 register convention
  (`arm64_aapcs64_registers`).
- **Printer scratch** (`anvil_mir_set_instr_scratch`): registers the printer
  overwrites while printing an instruction, before it has read its operands
  (x86-64: CL for a variable rotate count or, without BMI2 or below 32
  bits, shift count, RDX:RAX for division and
  the high half of a product, R11/RAX for conversions to floating point and
  dynamic allocation, R11 for a GOT address's addend past 32 bits, for a
  bit scan (`bsr`/`bsf`) whose zero case the printer fixes up and for an
  absolute value by `cmovs` of an operand nothing reads later
  (`x86_gas_abs_scratch`); `x64_annotate_printer_scratch`, next to the
  emitters; i386: CL for a variable shift on the same terms or a rotate, ECX
  for a bit scan fixed up by `cmov` and for an absolute value in the
  sign-spread form or by such a `cmovs`, `x86_annotate_printer_registers`, which also
  marks EDX:EAX of division and high products and EAX of dynamic allocation
  as clobbers, since those read their operands first; ARM64: x9 and x10 for
  an atomic read-modify-write or compare-and-swap, x11 too for the exclusive
  loop without the ARMv8.1 atomics, `arm64_allocation_clobbers`). Unlike a
  clobber, a scratch register holds none of the instruction's operands or its result
  either; elsewhere it is an ordinary pool register. The exceptions are
  the register an instruction forms its result in
  (`anvil_mir_set_instr_result_reg`): the result may take it, the allocator
  hints it there, and the printer then copies nothing out (one rule for
  both x86 widths, `x86_gas_result_register`, recorded by the annotation
  and read back by the emitters from `anvil_mir_instr_info_t.result_reg`:
  a quotient in RAX/EAX, a remainder in RDX/EDX, AL for the x86-64 byte
  forms, the high half of a product in RDX/EDX; i386 division and high
  products clobber EDX:EAX rather than use them as scratch), and the
  register it reads an
  operand from (`anvil_mir_set_instr_operand_reg`): that operand alone may
  live there, across the instruction too, the allocator hints it there, and
  the printer copies nothing in (x86's variable shift and rotate counts in
  CL, `x86_gas_annotate_count`). The allocation verifier and the
  held-register reuse take the scratch write of that register as keeping
  the operand (`anvil_mir_instr_overwrites`). ARM64 and PowerPC have no
  instruction with an operand or a result in a fixed register; SystemZ's
  division and multiplication pair R0:R1 is outside the pool.
- **Copy coalescing** (`anvil_mir_coalesce_copies`): removes copies between
  single-definition values within a block, and folds PHI moves (`t = op;
  x = COPY t`) by letting `op` write `x` when nothing in between touches it,
  across a straight predecessor or, for a back edge's move block, across a
  conditional branch whose other target `x` is not live into (block
  liveness, recomputed after each rewrite). The PHI-move part runs once
  before test blocks are duplicated too (a copied test gives `t` a second
  definition), so a single-block loop's step updates in place.
- **Register allocation** (`anvil_regalloc_linear_scan_classes`,
  `src/machine/regalloc.c`): linear scan over typed virtual registers with
  per-class pools (`anvil_regalloc_class_config_t`). Pools list caller-saved
  registers first, so values that do not cross a call need no save. Copy
  hints place a value copied to or from a fixed register (arguments, results)
  in that register, and the two sides of a plain copy in one register, as
  those of a truncation and of an extension the printer prints as a copy
  (above). A
  fixed-register interval that displaces an allocated value moves it to a free
  register before spilling it; spilled single-definition values are split at
  clobbers and allocation reruns. Values keep their per-block live ranges
  (lifetime holes; a block's instructions need not be contiguous, since a
  copied test keeps its block, so the ranges are sorted and merged once
  built): a register is free for a value whose ranges do not meet
  those of its active holders, so a value dead across an inner loop leaves
  its register to the loop's values. Within a block, a value live into it,
  read and then defined again (a loop-carried value updated mid-block) is
  free between its last read and that definition, where its update (`crc >>
  8`, say) may take its register. Copy hints try up to four partners and
  their partners. In a two-address class a result prefers its first
  operand's register, then, for an integer operation that commutes, its
  second operand's (the printers swap the operands); a select's result
  either arm's (the printers move the other in under the condition or its
  complement), the second first, but in a two-address class an arm only
  the select reads (free from there on) first, also in a class whose selects copy (`select_copies`:
  PowerPC FPRs, and GPRs without `isel`, branch around one copy); a value
  whose register
  such a result wants prefers, among the free registers, one that survives
  that result's clobbers too, and, when it is the result's first operand,
  the register the result is fixed to (a returned value: `movl %edi, %eax;
  shll $4, %eax; subl %edi, %eax` with no copy after). `narrow_bits`/`narrow_regs` keep small
  values in the registers that have a form of their width (i386: bytes and
  booleans in EAX-EDX); reloads follow the same rule, the reload of a first
  operand into its result's register included. `base_regs` names the
  registers that address memory best (m68k: the address registers): a
  value a load or store takes as its address, its copies, the sums with it
  on the left (`p + x`, `p - x`) and the left operand of a constant step
  that is one (`p` of `p + k`) first try a free one of them, and follow a
  copy or two-address partner only into one of them; every other value
  first tries a free register outside them. A wider value that
  finds only a register outside `narrow_regs` free takes a narrow register
  instead where a wider holder outliving it can move to that register (free
  over the holder's whole interval) and a narrow value starts between their
  ends (`narrow_register_swap`): the narrow register then comes free for it
  where it would otherwise spill a value. The search stays linear: one
  backward pass over the values by start records where the next narrow
  value starts, and a register's holders over an interval are the active
  values that overlap it and the expired ones whose furthest end lies past
  its start (`busy_registers`, which also places a value a fixed register
  displaces, `relocation_register`). A class config's `aliases` (`anvil_regalloc_alias_t`) name registers that are registers of
  another class too, one storage (the allocation records them on the
  function, both ways; `anvil_mir_get_register_alias` and
  `anvil_mir_registers_overlap` read them, `anvil_mir_mark_aliases` widens a
  register mask by them): a value in either keeps the other from holding
  anything where it lives (`register_held`), a clobber or printer scratch of
  either destroys a value in both, and so does a call that preserves the
  alias only in part (`register_survives`; printer scratch of the alias over
  the value's whole interval), a fixed register displaces
  the holder of its alias within that holder's class, views do not move
  into a register whose alias holds a value, a loop split
  (`anvil_mir_split_around_loops`) takes no register whose alias a value in
  the loop holds, an instruction there writes or a call there keeps only in
  part, and the verifier's clobber
  check and register walk (`anvil_mir_register_walk_step`) count a write to
  one as a write to both, and reject two values live into a block in one
  storage. Reloads take no register with an alias (the pool registers
  `reload_configs` adds skip them; `anvil_regalloc_allocate` and the spill
  materialization refuse a spill scratch register with one), so the scratch
  occupancy sees one class at a time; the reload into an instruction's
  result register checks the other operands and the written registers
  through the alias, and the reload cache forgets what a write to the alias
  destroys. The printers' shared scans (`anvil_mir_isel_fold_reader`,
  `anvil_mir_isel_keeps`, `anvil_mir_isel_next_gpr_access`,
  `anvil_mir_isel_writes` and so the callee-saved registers a prologue
  saves) see a write to a register's alias as a write to it. Only a target
  with two classes over one register file needs aliases: x86 and ARM64 keep
  scalar FP and vectors in one class; PowerPC's VSX registers vs0 to vs31 are
  its FPRs (R101), and SystemZ's vector registers V1 to V13 (z13) are F1 to
  F13, the aliases of its vector class (`systemz_vector_fprs`, doc/MAINFRAME.md).
- **Spill materialization** (`anvil_mir_materialize_spills`): inserts
  `SPILL_LOAD`/`SPILL_STORE` (or recomputes the value: a general-register
  constant, a scalar FP constant the target builds in one instruction, a
  symbol's or a frame slot's address, each whose printer needs no temporary
  of its own) in a
  register of the per-target scratch pool or, where every scratch register
  holds a value there, in any other register of the class's pool that no value occupies
  over the bundle (occupancy indexed per register: sorted ranges and their
  running end, two binary searches per query), checked per
  bundle (RET_VALUE_PART…RET, CALL…CALL_RESULT, a compare whose result has
  a register with the SELECT right after that reads it, so that reloads never
  separate a select from the flags it reads; when an allocation cannot fit
  its reloads so, it retries once without those select bundles) against the
  scratch registers
  free there (and not printer scratch of the bundle) before anything is
  rewritten; in a bundle of several instructions the members' results are
  off limits too (they are written together, before the spill stores). The
  spilled first operand of an operation computed into it
  (`anvil_mir_op_overwrites_first`) reloads into the result's register when no
  other operand holds it, so a two-address form needs no copy. A spilled
  result reuses its instruction's first reload register; a COPY
  between a register and a spill slot becomes the store or load itself. With
  `printer_declares_writes` on a scratch config (x86), a register keeps
  serving the value it reloaded or stored for later uses in its block until
  something declared writes it, or a call keeps only the register's low bits
  of it (a partially preserved register holding a wider value; the
  allocation records the class configs' `partially_preserved` and
  `preserved_bits` on the function, and `anvil_mir_call_loses_upper_bits`
  is the one rule, aliases included, shared with the loop split and the
  register walk). It fires for Win64 YMM values in xmm6 to xmm15 and AAPCS64
  128-bit values in v8 to v15; PowerPC's f14 to f31 keep 64 bits, which
  every FPR value fits (a vector reaches them only through an alias), and
  i386 and SystemZ preserve no register in part.
  `anvil_regalloc_allocate` runs both: with the spill scratch registers in the
  pool first, reloading where nothing occupies them; where a bundle's reloads
  do not fit, the values occupying scratch registers there are spilled
  (`anvil_mir_spill_for_scratch`, a few rounds; never a value two or more
  copies, truncations or extension views share a register with: spilled
  alone it would leave those views, defined apart, live together in one
  register); failing that, allocation
  reruns with the first 1, 2, ... scratch registers of each class out of the
  pool. The check of a bundle of one counts the reload into the result's
  register as needing no scratch register, as the materialization does.
  A value two of whose views (a copy, truncation or extension sharing its
  register) hold that register at once is not spilled for scratch: each
  view would then be written from a reload into the register the other
  still holds.
- **Splitting around loops** (`anvil_mir_split_around_loops`, after the
  linear scan, before spill materialization): a value spilled for its whole
  life keeps a register inside each loop that refers to it, where one is
  free (no allocated value occupies it in the loop or at its edges, no split
  of a loop sharing blocks with it or joined to it by a branch holds it; not
  a scratch register while another is free; narrow restrictions and
  partially preserved registers across calls respected). Loops are the hot
  natural loops (above), innermost first; a split of the same value in an
  inner loop lends its register to the outer one. On every edge where the value's names differ
  and it is live into the target, the value is copied: from the slot into a
  split (the reload), between splits, and back to the slot (the store) only
  from a dirty split, one whose loop writes the value or that an edge fills
  from a dirty split (to a fixed point), since a clean split holds what the
  slot does. It runs once per allocation attempt, right after the first
  linear scan: the scratch-reservation rounds allocate the split function
  again without splitting it again, and the retry with unbundled selects
  splits anew. The copies go before an unconditional branch, or in a landing
  block on a conditional edge (so a path that skips the loop runs nothing;
  both sides of a branch whose targets are one block take it), copies out
  of loops before copies into others. Spill materialization turns copies
  from and to the slot into the reload and the store. A function with no
  loop is left as it is. A value recomputed in one instruction stays as it
  is (a target may fold a frame or symbol address into the access).
- **Held-register reuse** (end of `anvil_regalloc_allocate`): following
  each block by the allocation verifier's own walk of register contents
  (`anvil_mir_register_walk_t`), which also numbers equal values (a copy of
  one class and width takes its operand's number, any other value its
  register's contents; a value holds the low bits of the contents its
  number names, so two values of one width with one number hold the same
  bits), a copy into a register that already holds a value of its width
  equal to its source reads that value instead and prints nothing: an
  argument copied out of its register to survive calls is not copied back
  into it for the first call (`movl %edi, %ebx; call h` with no `movl
  %ebx, %edi`). A copy of an extension printed as a copy (above) whose
  operand that register still holds, equal to what the extension read,
  becomes the extension itself, in place. The verifier then checks each read
  the rewrite introduced as it checks any other; the equality of values the
  rewrite relies on is the walk's own, which no second model checks. Only
  values live into the block or defined in it are read so, before anything
  writes their register: their lives grow within the block.
- **Spill choice**: when no register is free, a value recomputable from
  nothing in one instruction (constant, symbol or frame address) is given
  up first: it costs a recomputation per use, no memory traffic (one rule
  for the allocator and spill materialization:
  `anvil_mir_recompute_definitions`). Densities (use weight over the
  positions a value holds a register at) compare exactly, in integers
  (`anvil_mir_density_compare`). What one
  instruction means is the target's (`anvil_mir_func_set_recompute_costs`,
  from `anvil_mir_allocation_t`): its `expensive_constant` rule (PowerPC
  `lis`+`ori`, ARM64 more than one `movz`/`movn`/`movk`/`orr` or a
  floating constant `fmov` does not encode, SystemZ constants beyond the
  immediate forms; none on x86) and `symbol_addresses_expensive` (ARM64 `adrp`+`add`,
  PowerPC `addis`+`addi`; x86 and SystemZ take one instruction, i386
  assuming position-dependent code, as its registerless marking does). An
  expensive value competes by its weight like any other, so a division
  multiplier used in a loop keeps its register instead of being rebuilt on
  every iteration. A scalar FP constant is recomputable only where it is
  not expensive (`xorps` or one literal-pool load on x86, i386 again
  assuming position-dependent code, where position-independent code builds
  a nonzero one through the frame in two or three instructions; ARM64
  `movi` or an encoded `fmov`; PowerPC +0.0 with VSX; never on SystemZ, whose literal-pool loads the rule counts
  as expensive): one load costs no more than the reload and spares the
  spill store. It is not given up first: a literal-pool load costs what a
  reload does, so it keeps its register by its weight (bench/ir `fpselect`
  on i386 keeps its zero and 0.25 in registers across its loop). An
  incoming stack argument
  counts as one where the target reads it from one address anywhere in the
  body (`anvil_mir_allocation_t.incoming_args_reloadable`: x86-64, i386,
  ARM64 and PowerPC read the caller's area through the frame): spilled, it
  is read again from its own slot at each use, with no store and no slot
  of its own, unless the function stores a sibling call's arguments into
  that area (`writes_incoming_args`, "Sibling Calls"). SystemZ reads
  arguments through the parameter list in R1, which a call replaces, so a
  spilled argument keeps a spill slot there.

### Backend Interface

```c
typedef struct {
    const char *name;              // Human-readable name
    anvil_arch_t arch;             // Architecture enum value
    
    // Initialize backend state
    anvil_error_t (*init)(anvil_backend_t *be, anvil_ctx_t *ctx);
    
    // Free backend resources
    void (*cleanup)(anvil_backend_t *be);
    
    // Clear cached IR pointers (called before module destruction)
    void (*reset)(anvil_backend_t *be);
    
    // Prepare/lower IR before code generation (optional)
    // Called automatically by anvil_module_codegen() before codegen_module()
    anvil_error_t (*prepare_ir)(anvil_backend_t *be, anvil_module_t *mod);
    
    // Generate code for entire module
    anvil_error_t (*codegen_module)(anvil_backend_t *be, anvil_module_t *mod,
                                     char **output, size_t *len);
    
    // Generate code for single function (optional)
    anvil_error_t (*codegen_func)(anvil_backend_t *be, anvil_func_t *func,
                                   char **output, size_t *len);
    
    // Return architecture information
    const anvil_arch_info_t *(*get_arch_info)(anvil_backend_t *be);

    // ... ABI, va_arg, atomics, vector costs, relocation models ...

    // The widest vector, in bytes, the vectorizers should form of `element`
    // lanes on the current CPU (NULL or 0: no vectors); they choose by
    // vector_operation_cost among the power-of-two widths up to it.
    size_t (*preferred_vector_bytes)(anvil_backend_t *be, anvil_type_t *element);
    // Optional: the widest vector of `element` lanes the CPU runs, which a
    // width limit the user sets may reach past the tuning (NULL:
    // preferred_vector_bytes).
    size_t (*widest_vector_bytes)(anvil_backend_t *be, anvil_type_t *element);

    // Optional: the convention an internal function called only directly
    // may take instead of the default (ANVIL_CC_DEFAULT: none).  Codegen
    // preparation then rewrites such functions and their calls (i386:
    // fastcall, the first two integer arguments in ECX/EDX).
    anvil_cc_t (*local_call_convention)(anvil_backend_t *be);

    // Optional: whether, under the current ABI, a call whose result the
    // function returns may release the frame and jump to the callee
    // (NULL: never; "Sibling Calls").
    bool (*sibling_calls)(anvil_backend_t *be);

    // Optional: the general or vector registers of the current CPU, for
    // passes weighing register pressure (NULL: num_gpr and num_fpr).
    unsigned (*register_count)(anvil_backend_t *be, anvil_register_file_t file);

    // Optional: the CPU model the current ABI's platform assumes when the
    // client names none (NULL or ANVIL_CPU_GENERIC: anvil_arch_default_cpu).
    anvil_cpu_model_t (*default_cpu)(anvil_backend_t *be);

    // Optional: how a block memory operation is performed (doc/IR.md,
    // "Block Memory Operations"): the shared expansion, the module's
    // routine, or natively by the backend (NULL: anvil_mem_default_lowering).
    anvil_mem_lowering_t (*mem_lowering)(anvil_backend_t *be, const anvil_mem_request_t *request);
    // Required: how a decimal operation the integer expansion takes is
    // performed: expanded into integers, or left a call ("Decimal
    // arithmetic").
    anvil_decimal_lowering_t (*decimal_lowering)(anvil_backend_t *be, const anvil_decimal_request_t *request);
    // Optional: the assembly syntax the target prints under `abi` (NULL:
    // the architecture's, anvil_arch_info_t.syntax, under every ABI).
    anvil_syntax_t (*abi_syntax)(anvil_backend_t *be, anvil_abi_t abi);
} anvil_backend_ops_t;
```

### IR Preparation Phase

The `prepare_ir` callback is called automatically before `codegen_module` to allow architecture-specific IR preparation:

```c
static anvil_error_t myarch_prepare_ir(anvil_backend_t *be, anvil_module_t *mod)
{
    myarch_backend_t *priv = be->priv;
    
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        if (!func->is_declaration) {
            // Analyze function (detect leaf functions, calculate stack layout)
            myarch_analyze_function(priv, func);
            
            // Lower unsupported operations
            // myarch_lower_unsupported_ops(priv, func);
            
            // Perform target-specific peephole optimizations
            // myarch_peephole_optimize(priv, func);
        }
    }
    
    return ANVIL_OK;
}
```

**Use cases for `prepare_ir`:**
- **Function analysis**: Detect leaf functions, calculate stack frame layout
- **IR lowering**: Convert unsupported operations to sequences of supported ones
- **Type legalization**: Split 64-bit operations on 32-bit targets
- **Peephole optimization**: Target-specific optimizations at IR level
- **Register pressure analysis**: Insert spill/reload hints

### Target-Specific Choices

There are no per-backend IR optimization passes. Generic passes in
`src/opt/` and the MachineIR passes in `src/machine/` read what a target can
do from its descriptor and its vtable hooks; instruction selection proper
(immediate forms, folded operands, flag reuse) happens in each printer on the
shared isel facts (`src/backend/common/mir_isel.h`).

### Architecture Information

`anvil_arch_info_t` (`include/anvil/anvil.h`, one entry per architecture in
`src/core/context.c`, read through `anvil_ctx_get_arch_info`) holds the
static facts: pointer, address and word sizes, register counts, endianness,
stack direction, the floating-point formats, `exact_float_features` (the
CPU features under which floating loads, stores and copies keep every bit
pattern, a signalling NaN included: SSE2 on i386, whose x87 loads quiet one;
none needed elsewhere) and `inexact_float_features` (those under which they
do not whatever else the CPU has: m68k's FPU, whose loads convert into its
own format; `anvil_ctx_float_copies_exact` reads both), and the address and loop forms
the passes shape code for: `index_scales` and `index_scale_access` (scaled
indexes the accesses fold; `index_scale_features` names the CPU features
that add a scale, which `anvil_ctx_get_arch_info` folds into
`index_scales` for the context's CPU and `anvil_arch_index_scale_folds`
answers for any feature set), `address_increments` and
`address_increment_bytes` (pre/post-increment accesses), `counter_branches`
(decrement-and-branch counters), `narrow_results_zero_extended` (a
32-bit operation leaves the 64-bit register zero above it: x86-64, ARM64),
`writes_imply_reads` (no protection allows a write without a read, so a store faults
wherever a load of its bytes would: x86 and SystemZ) and `loop_align` (the loop
alignment of a CPU model the table does not name, "Loop alignment" above),
and the core's own target policy:
`syntax` (the one assembly syntax printed), `wide_scalar_align` (the ABI
alignment of 64-bit integers and doubles: four on i386, two on m68k),
`max_scalar_align` (a cap on every scalar's and pointer's alignment: two on
m68k; 0 for none), `aligned_access_bytes` (a scalar access wider than a byte
faults, or traps to the system's alignment handler, at an address that is not
a multiple of the smaller of its size and this many bytes: two on m68k, eight
on ppc64le, 0 for none; unless the CPU has the features of
`misaligned_access_features`, which `anvil_ctx_get_arch_info` folds in for the
context's CPU: m68k without `ANVIL_FEATURE_M68K_UNALIGNED`, ppc64le without
`ANVIL_FEATURE_PPC_ISA207`; elsewhere any byte, x86 at any address, ARM64 in
normal memory, PowerPC's integer loads in big-endian mode, the SystemZ
family's byte-oriented operands since System/370; the block memory
expansion, load combining and m68k's by-value aggregates read it) and
`cc_rules` (per
group of ABIs, the convention the default and its synonyms mean and those
kept as they are), which `anvil_cc_resolve`, the data layout and
`anvil_ctx_set_syntax` read instead of switching on the architecture. What depends on the CPU model, or on a
value, is a hook of `anvil_backend_ops_t` instead:
`vector_operation_cost` (lane operations per CPU features),
`preferred_vector_bytes` (the widest vector of a lane type the vectorizers
form on the CPU, a tuning choice: the widest load row of the target's vector
table, on x86 narrowed by the model's tuning), `widest_vector_bytes` (optional:
the rows' widest, which a width limit the user sets may reach), `register_count` (the general and vector
registers of the CPU, for register-pressure rules; x86-64 answers 32 vector
registers with the EVEX forms, the other backends leave it NULL, so the
architecture's `num_gpr`/`num_fpr` serve),
`indexed_displacement` (whether base + index + a given displacement is one
access: x86 any disp32; SystemZ D(X,B) with 12 bits, or signed 20 with the
long-displacement facility; ARM64 and PowerPC have no such form),
`local_call_convention`, `sibling_calls` (whether the ABI lets a call in
return position become a jump: the `sibling_calls` field of each ABI
descriptor, false for the SystemZ MVS linkage), `shift_subtract_multiplies` (whether x * (2^k - 1)
runs sooner as (x << k) - x: x86, ARM64, and the PowerPC cores whose
multiply takes four or more cycles, POWER8 to Power11),
`select_spreads_constant_adds` (x86; SystemZ with distinct operands),
`select_branchless` (a capability, no price: whether the code generator
prints a select without a branch, from the predicates its printer applies;
the query, `anvil_select_query_t`, gives the value's kind, whether the
condition is an FP compare of the select's block that only the select
reads and its predicate, whether an arm is computed for the select alone,
and whether the function keeps the FP environment; if-conversion reads it
through `anvil_ctx_select_branchless`, which answers false for a vector by
a scalar condition, an aggregate or a long double. x86 integers where the
classes take general registers (`X64_SELECT_CLASSES`; i386
`x86_select_classes`: CMOVcc from the P6, the i486 branches), an FP value
in SSE registers only by its FP compare and as `x86_sse_fp_select_masks`
says, the printer's own rule (one mask compare; without AVX its inverse
too and both arms ready, so an arm computed for the select keeps the
branch); ARM64 every integer and FP value (`csel`, `fcsel`); PowerPC
integers with `isel` (`ppc_isel_selects`: e500, e5500, e6500, POWER7 and
later; the G3, the G4 and the 970 branch), FP values on POWER9 and later by
their FP compare where one VSX compare gives the mask
(`ppc_vsx_fp_selects`, `ppc_vsx_fp_mask_compare`, as `ppc_fp_select_plan`;
`fsel` for a compare with zero is not told apart); SystemZ integers with
load on condition (`systemz_loads_on_condition`, z196), FP values never,
under both linkages; m68k nothing, as no 680x0 or ColdFire model has a
conditional move and its lowering selects by a branch around a copy),
`compare_immediate` (the constants a compare holds in the instruction, per
target and CPU facility), `operation_immediate` (the constants an add, sub,
mul, AND, OR or XOR takes without a register: x86 an imm32, ARM64 an
arithmetic or bitmask immediate, PowerPC `addi` (`paddi` with the prefixed
forms), `mulli`, `andi.`, a
rotate-and-mask (inside a loop only one that prints alone: a 64-bit
function's wrapping 32-bit mask, `rlwinm` then the `rldicl` that clears
the high word, and a 64-bit mask of two `rldicl` keep the constant in a
register, which the MachineIR hoists out of the loop; `ppc_takes_immediate`
asks the natural loops), `ori`, `xori`, SystemZ `AHI`, `MHI`, a 32-bit logical
operation's literal or `RISBG`; the same rule as each instruction
selector's, which the known-bits pass reads when it picks a constant),
`default_cpu` (the model the ABI's platform
assumes: ARM64 Darwin `apple-m1`; no other backend implements it),
`mem_lowering` (whether a block memory operation is expanded, called or kept
for the backend's own instructions, a volatile one excepted: it never reaches
the hook and is always expanded; the SystemZ HLASM forms always expand, so
HLASM code calls no routine; the other targets, Linux s390x included, take
`anvil_mem_default_lowering`, straight code up to 8 accesses, otherwise the
routine when the module registers one, else a loop; no target performs one
natively yet, doc/REVIEW.md R213 to R216) and `division_cost` (an integer
division's or remainder's price, which division by a constant weighs its
reciprocal against: every backend, the 31-bit SystemZ variants in
instructions).

### Debug Information

A front end describes the source through the public API (doc/API.md,
"Source-Level Debug Information"): the module's debug files and the
location of each instruction and function (doc/IR.md, "Source locations").
Code generation carries the locations to the output; a module without debug
files compiles to the same text as before they existed.

- Lowering (`anvil_ir_lower_function`) sets each IR instruction's location on
  the MachineIR function before lowering it
  (`anvil_mir_func_set_debug_loc`); every MachineIR instruction it adds takes
  it, and the location is cleared after the body. Spill code, rematerialized
  values, constants hoisted out of loops and the copies allocation and the
  printers' preparation add have none; a frame address recomputed next to
  each of its readers takes the reader's.
- Rows go only where the file table they name is printed. Module code
  generation prints the table (`anvil_dwarf_module_begin`) and gives each
  MachineIR function its IR function after lowering it
  (`anvil_mir_func_set_debug_source`); the printers print rows only for a
  function that has one, of a module with debug files, and treat a location
  naming a file the module does not hold as none. The single-function entry
  points (the backends' `codegen_func`, `anvil_ppc_codegen_func`, and a
  function lowered and printed through the MachineIR API) print no table
  and so no rows: their text assembles on its own. The MachineIR API prints
  no table either, so a caller of it leaves the debug source unset unless it
  writes the format's `.file` table in the same text itself.
- The GNU-syntax printers write the line table as directives, which the
  assembler encodes, through the hooks of `src/backend/common/dwarf.h`:
  `anvil_dwarf_module_begin` at the module's start (the file table,
  `.file`), `anvil_dwarf_lines_begin` at the function's entry label (a row
  at the function's declaration, or its first located instruction in
  MachineIR order, or line 0 when it has none),
  `anvil_dwarf_lines_block` at each block's label, `anvil_dwarf_lines_instr`
  before and `anvil_dwarf_lines_instr_done` after each instruction. A row
  (`.loc file line column`) is printed before an instruction whose location
  differs from the last printed, and taken back when the instruction printed
  nothing after it (folded into the next one). An instruction without a
  location continues the row before it, except at a block's start, where it
  gets a row of line 0 (no source line): the block printed before need not
  run before it. The first row with a location other than the entry row's
  carries `prologue_end`, once per function: after the frame's setup and
  the parameters' homing in a function that sets its frame up at the entry;
  in one whose first blocks run without a frame, it is the first row of
  those blocks (before the frame's setup, which runs on one path only), and
  the frame block prints the entry row again for the setup. A row is
  printed at the end of the text and taken back only from the end, before
  anything later records an offset: the branch reach and flag folds
  (`branch_reach.c`, `print_flags.c`) keep offsets into the printed text,
  and a directive counts as no bytes there.
- What a format's assemblers take is the descriptor's `dwarf_version`
  (`anvil_obj_format_t`, `obj_format.c`), never a branch on the target:
  5 for ELF (files numbered from 0, the unit's primary file, each
  `.file N "directory" "name"`), 4 for Mach-O and COFF (files from 1, each
  `.file N "path"` with the directory joined: the MinGW GNU assembler takes
  no directory string before DWARF 5), 0 for none. The ELF form needs a
  DWARF 5 assembler: GNU as 2.35 or later, or clang. A GNU-syntax target
  takes its format's descriptor and calls the same hooks from its printer
  (Linux s390x does, through `systemz_asm_ops_t.format`; its HLASM forms,
  whose descriptor is NULL, print no rows).

The debug information entries go out as directives too, from the same
hooks and the debug types and variables of doc/API.md ("Debug types and
variables"):

- `anvil_dwarf_module_begin` starts a unit (`anvil_dwarf_unit_t`, kept on the
  module while its code is generated) with the format and the globals'
  configuration (`anvil_gnu_globals_config_t`, the one `anvil_gnu_emit_globals`
  uses, so a global's symbol is spelled the same in its entry and its
  definition). `anvil_dwarf_lines_begin` places a label at each function's
  entry, `anvil_dwarf_lines_end` one past its end, before `.cfi_endproc`, and
  writes the function's entry (a subprogram: name, range, declaration,
  external or not, result type, then its parameters in `arg_no` order and its
  locals) into the unit's buffer. `anvil_dwarf_module_end`, after the globals,
  prints `.debug_abbrev` (a fixed table) and `.debug_info` (the compile unit:
  producer, language, name and directory of file 1, the line table's offset,
  the range from the first function's label to the last one's end; then the
  types, the globals and the functions), and a label at the start of
  `.debug_line` for the unit's offset of it. Module code generation abandons
  the unit (`anvil_dwarf_module_abandon`) on every error return.
- Types are written once each, in creation order, referenced by label
  (`anvil_debug_typeN`) as offsets in the unit; strings are inline. Base
  types take `DW_ATE` encodings (the decimal ones `DW_ATE_packed_decimal` and
  `DW_ATE_numeric_string` with digit count, scale as DWARF's power of ten
  (the API's digits after the point, negated) and the `DW_DS` code of the
  type's sign position: unsigned, leading or trailing overpunch, leading or
  trailing separate, a signed packed decimal's half byte after its digits
  being trailing separate), function types `DW_AT_prototyped` as the API
  gives it, aggregates their
  members (bit-fields as `DW_AT_data_bit_offset`, unnamed bit-fields left
  out), and enumerations their constants (`DW_FORM_sdata` for a signed one,
  `DW_FORM_udata` of its size for an unsigned one).
- The unit's language is the module's `DW_LANG` code (none for `NONE` and
  `OTHER`); a DWARF 4 unit names a language DWARF 5 added by its
  predecessor, or none (doc/API.md, "Debug types and variables").
- Each abbreviation is also printed in variants, under its code plus the
  variant times the number of codes: without `DW_AT_decl_file` and
  `DW_AT_decl_line`, for a function without a source line (no declaration
  and no located instruction) or a variable without a source file (DWARF 5
  numbers the primary file 0, so no number says "none"); and with
  `DW_CHILDREN_no`, for an entry that could have children and has none (a
  function without variables, a function type without parameters and not
  variadic, a record
  or enumeration without members, an empty unit), which DWARF's checkers
  otherwise warn about.
- The length of a code range (a function's, the unit's) is a label
  difference, or where the descriptor's `debug_set_lengths` says so
  (Mach-O) an assembly-time symbol (`.set`) the data names: across the
  subsections `.subsections_via_symbols` makes of each symbol's code, a
  direct difference would be a relocation pair, which the debugger does not
  resolve within one object.
- A variable is located through the printer's `anvil_dwarf_slot_location_fn`:
  given a frame slot whose `source` (`anvil_mir_frame_slot_info_t`, set by
  `anvil_ir_lower_alloca` to the ALLOCA's result) is the variable's ALLOCA,
  it gives the DWARF register and offset the slot is at
  (`DW_OP_breg`, or `DW_OP_bregx` from register 32), or false when it has
  none: a function without a frame register for its slots, or a wrapped
  function (one whose frameless prefix runs before the frame exists), whose
  variables are then shown without a value. The frame register is the
  printer's: rbp (6) on x86-64, ebp (5) or esp (4) on i386, x29 (29) on ARM64,
  the register `ppc_frame_offset_base` names on PowerPC, and on Linux s390x
  the frame base (`systemz_emit_t.frame_reg`: r15, or r11 under dynamic
  allocation). The SystemZ printer prints a function again until its
  layout settles; `anvil_dwarf_mark` and `anvil_dwarf_rewind` take the unit
  back before each printing, so the entry is the kept printing's.
- The unit's offsets into `.debug_abbrev` and `.debug_line` are the
  descriptor's `debug_offset` directive (`.long` on ELF, `.secrel32` on COFF;
  NULL on Mach-O, where the offset of a section's start is 0), and its
  sections the descriptor's `debug_section` form.

`tests/run_gdb.py` (`make test-gdb`, the qemu targets with `SYSROOTS=DIR`)
checks the result in gdb on each Linux target: a program
built with MCC `-g -O0` (`tests/debug/gdb_program.c`), linked for the host
(its target, and i386 on x86-64) or with a target's C library and run under
`qemu-user -g` (the others of ARM64, PowerPC 32, 64 and 64 LE, Linux s390x,
with the gdb that reads every
architecture, `gdb-multiarch` or a `gdb` built for all of them), breaks at a
source line, prints a parameter, a structure through a pointer and a global,
the backtrace with the caller's line and local, and steps a line; a second
one built with `-g -O1` (`tests/debug/gdb_optimized.c`) prints a local kept
in memory (its address escapes) and the globals.

| Target | Format | DWARF | Line table | Entries | Checked with |
| --- | --- | --- | --- | --- | --- |
| x86-64 Linux | ELF | 5 | yes | yes | clang, llvm-dwarfdump --verify, GNU as, gdb |
| x86-64 Darwin | Mach-O | 4 | yes | yes | clang, llvm-dwarfdump --verify |
| x86-64 Windows | COFF | 4 | yes | yes | clang, llvm-dwarfdump --verify, MinGW GNU as |
| i386 Linux | ELF | 5 | yes | yes | clang, llvm-dwarfdump --verify, GNU as, gdb |
| i386 Darwin | Mach-O | 4 | yes | yes | clang, llvm-dwarfdump --verify |
| i386 Windows | COFF | 4 | yes | yes | clang, llvm-dwarfdump --verify, MinGW GNU as |
| ARM64 Linux | ELF | 5 | yes | yes | clang, llvm-dwarfdump --verify, GNU as, gdb under qemu |
| ARM64 Darwin | Mach-O | 4 | yes | yes | clang, llvm-dwarfdump --verify |
| PowerPC 32 (SysV) | ELF | 5 | yes | yes | clang, llvm-dwarfdump --verify, GNU as, gdb under qemu |
| PowerPC 64 (ELFv1) | ELF | 5 | yes | yes | clang, llvm-dwarfdump --verify, GNU as, gdb under qemu |
| PowerPC 64 LE (ELFv2) | ELF | 5 | yes | yes | clang, llvm-dwarfdump --verify, GNU as, gdb under qemu |
| z/Architecture Linux (s390x) | ELF | 5 | yes | yes | clang, llvm-dwarfdump --verify, GNU as, gdb under qemu |
| S/370, S/370-XA, S/390, z/Architecture (HLASM) | HLASM | none | no: deferred (doc/REVIEW.md, R142) | no | |

`debug_loc_regression` checks every row of this table through the API: the
file table (escaped names, absolute names, a primary file without a
directory), the rows (every one a line of the program or line 0, the
return's line and column, one `prologue_end` per function, in a function
whose first blocks run without a frame on the first of their rows), the
MachineIR locations, the single-function entry points printing no rows on
every target, the HLASM targets printing none, and that the text
without the `.file` and `.loc` directives is the text built without
locations, at O0 to O3; the MCC tests compare `-g` output the same way, and
cobcy's (`tests/run_tests.sh --debug`, in `make test-all`) its corpus, and
`smalltalk_lower_regression` a method unoptimized and optimized, all
through `asm_strip_debug` (`tests/asm_text.h`; the shell harnesses build
`tests/strip_debug.c` on it). `debug_info_regression` checks the entries
on the same targets: the API's validation and allocation failures, the unit
header and offsets, the producer, language, name, directory and range, each
kind of type, the globals, the parameters' order, the locals' frame
locations at -O0 (and none where the optimizer removed the slot), that the
text is deterministic and that it is unchanged without its debug
information. `make tests` then writes its module (several functions, one
without a line or variables, every kind of type) for each GNU target and
format, unoptimized and optimized (`debug_info_regression --emit DIR`), and
`tests/run_dwarf_verify.sh` assembles each with clang, removes the unwind
table (`llvm-objcopy`: llvm-dwarfdump resolves no s390x `R_390_PC32` in
`.eh_frame`, clang's objects alike) and requires `llvm-dwarfdump --verify`
to report no error and no warning (skipped without the three tools, found
on the path or beside clang, for a triple the clang does not assemble, and
for m68k, whose GNU syntax LLVM's m68k assembler does not read and whose
`R_68K_32` llvm-dwarfdump does not resolve); MCC's `run_debug_info_tests.sh` does the same for
`tests/debug/gdb_program.c` on its targets.

## Implementing a New Backend

### Step 1: Create Backend File

Create `src/backend/<arch>/<arch>.c`:

```c
#include "anvil/anvil_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

// Register names for your architecture
static const char *myarch_reg_names[] = {
    "R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7",
    // ...
};

// Register indices
#define MYARCH_R0   0
#define MYARCH_R1   1
// ...

// Backend private data
typedef struct {
    anvil_strbuf_t code;           // Output buffer
    anvil_strbuf_t data;           // Data section buffer
    int label_counter;             // For generating unique labels
    // Add your backend-specific state here
} myarch_backend_t;
```

### Step 2: Define Architecture Info

Add the architecture's entry to `arch_info_table` in `src/core/context.c`
(the one descriptor every pass and backend reads):

```c
[ANVIL_ARCH_MYARCH] = {
    .arch = ANVIL_ARCH_MYARCH,
    .name = "MyArch",
    .ptr_size = 4,                 // 4 bytes for 32-bit
    .addr_bits = 32,
    .word_size = 4,
    .num_gpr = 16,
    .num_fpr = 8,
    .endian = ANVIL_ENDIAN_LITTLE,
    .stack_dir = ANVIL_STACK_DOWN,
    .has_condition_codes = true,
    .has_delay_slots = false
},
```

### Step 3: Implement Init and Cleanup

```c
static anvil_error_t myarch_init(anvil_backend_t *be, anvil_ctx_t *ctx)
{
    (void)ctx;  // May be unused
    
    myarch_backend_t *priv = calloc(1, sizeof(myarch_backend_t));
    if (!priv) return ANVIL_ERR_NOMEM;
    
    anvil_strbuf_init(&priv->code);
    anvil_strbuf_init(&priv->data);
    priv->label_counter = 0;
    
    be->priv = priv;
    return ANVIL_OK;
}

static void myarch_cleanup(anvil_backend_t *be)
{
    if (!be || !be->priv) return;
    
    myarch_backend_t *priv = be->priv;
    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_destroy(&priv->data);
    free(priv);
    be->priv = NULL;
}

static void myarch_reset(anvil_backend_t *be)
{
    if (!be || !be->priv) return;
    
    myarch_backend_t *priv = be->priv;
    
    // Clear cached pointers to anvil_value_t
    // This prevents dangling pointers when modules are destroyed
    priv->label_counter = 0;
    // Reset any stack_slots, strings, or other cached IR pointers
}
```

The architecture's facts live in one place, its entry of the core table
(`arch_info_table` in `src/core/context.c`); a backend's `get_arch_info` is
`anvil_backend_arch_info`, which returns that entry.

### Step 4: Implement Code Emission Helpers

```c
// Emit file header
static void myarch_emit_header(myarch_backend_t *be, const char *module_name)
{
    anvil_strbuf_appendf(&be->code, "; Module: %s\n", module_name);
    anvil_strbuf_append(&be->code, "; Generated by ANVIL\n\n");
    anvil_strbuf_append(&be->code, ".text\n");
}

// Emit function prologue
static void myarch_emit_prologue(myarch_backend_t *be, anvil_func_t *func)
{
    anvil_strbuf_appendf(&be->code, ".global %s\n", func->name);
    anvil_strbuf_appendf(&be->code, "%s:\n", func->name);
    
    // Save frame pointer, allocate stack, etc.
    anvil_strbuf_append(&be->code, "    push rbp\n");
    anvil_strbuf_append(&be->code, "    mov rbp, rsp\n");
    // ...
}

// Emit function epilogue
static void myarch_emit_epilogue(myarch_backend_t *be)
{
    anvil_strbuf_append(&be->code, "    mov rsp, rbp\n");
    anvil_strbuf_append(&be->code, "    pop rbp\n");
    anvil_strbuf_append(&be->code, "    ret\n");
}

// Load a value into a register
static void myarch_emit_load_value(myarch_backend_t *be, anvil_value_t *val, int reg)
{
    if (!val) return;
    
    switch (val->kind) {
        case ANVIL_VAL_CONST_INT:
            anvil_strbuf_appendf(&be->code, "    mov %s, %lld\n",
                myarch_reg_names[reg], (long long)val->data.i);
            break;
            
        case ANVIL_VAL_PARAM:
            // Load parameter based on calling convention
            // ...
            break;
            
        case ANVIL_VAL_INSTR:
            // Result of previous instruction (may already be in a register)
            // ...
            break;
            
        // Handle other value kinds...
    }
}
```

### Step 5: Implement Instruction Emission

```c
static void myarch_emit_instr(myarch_backend_t *be, anvil_instr_t *instr)
{
    if (!instr) return;
    
    switch (instr->op) {
        case ANVIL_OP_ADD:
            myarch_emit_load_value(be, instr->operands[0], MYARCH_R0);
            myarch_emit_load_value(be, instr->operands[1], MYARCH_R1);
            anvil_strbuf_append(&be->code, "    add R0, R1\n");
            // Result is in R0
            break;
            
        case ANVIL_OP_SUB:
            myarch_emit_load_value(be, instr->operands[0], MYARCH_R0);
            myarch_emit_load_value(be, instr->operands[1], MYARCH_R1);
            anvil_strbuf_append(&be->code, "    sub R0, R1\n");
            break;
            
        case ANVIL_OP_MUL:
            // Handle multiplication
            break;
            
        case ANVIL_OP_SDIV:
        case ANVIL_OP_UDIV:
            // Handle division
            break;
            
        case ANVIL_OP_AND:
        case ANVIL_OP_OR:
        case ANVIL_OP_XOR:
        case ANVIL_OP_NOT:
            // Handle bitwise operations
            break;
            
        case ANVIL_OP_SHL:
        case ANVIL_OP_SHR:
        case ANVIL_OP_SAR:
            // Handle shifts
            break;
            
        case ANVIL_OP_CMP_EQ:
        case ANVIL_OP_CMP_NE:
        case ANVIL_OP_CMP_LT:
        case ANVIL_OP_CMP_LE:
        case ANVIL_OP_CMP_GT:
        case ANVIL_OP_CMP_GE:
            // Handle comparisons
            break;
            
        case ANVIL_OP_LOAD:
            myarch_emit_load_value(be, instr->operands[0], MYARCH_R0);
            anvil_strbuf_append(&be->code, "    load R0, [R0]\n");
            break;
            
        case ANVIL_OP_STORE:
            myarch_emit_load_value(be, instr->operands[0], MYARCH_R0);  // value
            myarch_emit_load_value(be, instr->operands[1], MYARCH_R1);  // address
            anvil_strbuf_append(&be->code, "    store [R1], R0\n");
            break;
            
        case ANVIL_OP_BR:
            anvil_strbuf_appendf(&be->code, "    jmp %s\n",
                instr->true_block->name);
            break;
            
        case ANVIL_OP_BR_COND:
            myarch_emit_load_value(be, instr->operands[0], MYARCH_R0);
            anvil_strbuf_append(&be->code, "    test R0, R0\n");
            anvil_strbuf_appendf(&be->code, "    jnz %s\n",
                instr->true_block->name);
            anvil_strbuf_appendf(&be->code, "    jmp %s\n",
                instr->false_block->name);
            break;
            
        case ANVIL_OP_RET:
            if (instr->num_operands > 0) {
                myarch_emit_load_value(be, instr->operands[0], MYARCH_R0);
                // Move to return register if needed
            }
            myarch_emit_epilogue(be);
            break;
            
        case ANVIL_OP_CALL:
            // Handle function calls
            break;
            
        default:
            anvil_strbuf_appendf(&be->code, "    ; Unimplemented: op %d\n",
                instr->op);
            break;
    }
}
```

### Step 6: Implement Block and Function Emission

```c
static void myarch_emit_block(myarch_backend_t *be, anvil_block_t *block)
{
    if (!block) return;
    
    // Emit block label
    anvil_strbuf_appendf(&be->code, "%s:\n", block->name);
    
    // Emit all instructions
    for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
        myarch_emit_instr(be, instr);
    }
}

static void myarch_emit_func(myarch_backend_t *be, anvil_func_t *func)
{
    if (!func) return;
    
    myarch_emit_prologue(be, func);
    
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        myarch_emit_block(be, block);
    }
    
    anvil_strbuf_append(&be->code, "\n");
}
```

### Step 7: Implement Module Code Generation

```c
static anvil_error_t myarch_codegen_module(anvil_backend_t *be,
                                            anvil_module_t *mod,
                                            char **output, size_t *len)
{
    if (!be || !mod || !output) return ANVIL_ERR_INVALID_ARG;
    
    myarch_backend_t *priv = be->priv;
    
    // Reset buffers
    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_destroy(&priv->data);
    anvil_strbuf_init(&priv->code);
    anvil_strbuf_init(&priv->data);
    
    // Emit header
    myarch_emit_header(priv, mod->name);
    
    // Emit all functions
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        myarch_emit_func(priv, func);
    }
    
    // Emit data section
    if (mod->num_globals > 0) {
        anvil_strbuf_append(&priv->code, "\n.data\n");
        for (anvil_global_t *g = mod->globals; g; g = g->next) {
            anvil_strbuf_appendf(&priv->code, "%s: .long 0\n",
                g->value->name);
        }
    }
    
    // Return output
    *output = anvil_strbuf_detach(&priv->code, len);
    return ANVIL_OK;
}

static anvil_error_t myarch_codegen_func(anvil_backend_t *be,
                                          anvil_func_t *func,
                                          char **output, size_t *len)
{
    if (!be || !func || !output) return ANVIL_ERR_INVALID_ARG;
    
    myarch_backend_t *priv = be->priv;
    
    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_init(&priv->code);
    
    myarch_emit_func(priv, func);
    
    *output = anvil_strbuf_detach(&priv->code, len);
    return ANVIL_OK;
}
```

### Step 8: Export Backend Operations

```c
const anvil_backend_ops_t anvil_backend_myarch = {
    .name = "MyArch",
    .arch = ANVIL_ARCH_MYARCH,
    .init = myarch_init,
    .cleanup = myarch_cleanup,
    .reset = myarch_reset,
    .codegen_module = myarch_codegen_module,
    .codegen_func = myarch_codegen_func,
    .get_arch_info = anvil_backend_arch_info
};
```

### Step 9: Register Backend

Add to `include/anvil/anvil.h`:

```c
typedef enum {
    ANVIL_ARCH_UNKNOWN = 0,
    ANVIL_ARCH_X86,
    ANVIL_ARCH_X86_64,
    ANVIL_ARCH_S370,
    ANVIL_ARCH_S370_XA,
    ANVIL_ARCH_S390,
    ANVIL_ARCH_ZARCH,
    ANVIL_ARCH_PPC32,
    ANVIL_ARCH_PPC64,
    ANVIL_ARCH_PPC64LE,
    ANVIL_ARCH_ARM64,
    ANVIL_ARCH_MYARCH,      // Add your architecture (before ANVIL_ARCH_COUNT)
    ANVIL_ARCH_COUNT
} anvil_arch_t;
```

Register it in `src/core/backend.c` (backends are registered at startup via
`anvil_register_backend()` in `anvil_init_backends()`):

```c
extern const anvil_backend_ops_t anvil_backend_myarch;

/* In anvil_init_backends(): */
anvil_register_backend(&anvil_backend_x86);
anvil_register_backend(&anvil_backend_x86_64);
anvil_register_backend(&anvil_backend_s370);
anvil_register_backend(&anvil_backend_s370_xa);
anvil_register_backend(&anvil_backend_s390);
anvil_register_backend(&anvil_backend_zarch);
anvil_register_backend(&anvil_backend_ppc32);
anvil_register_backend(&anvil_backend_ppc64);
anvil_register_backend(&anvil_backend_ppc64le);
anvil_register_backend(&anvil_backend_arm64);
anvil_register_backend(&anvil_backend_myarch);  // Add your backend
```

Add every component source to `BACKEND_SRCS` in the `Makefile`. Use the
explicit family source lists as examples, and give source files unique basenames
where they become archive members. Compiler-generated dependency files track
internal headers. Library creation replaces the archive so removed source files
cannot survive as stale object members.

## Calling Conventions

### Handling Parameters

Different architectures pass parameters differently:

The x86 and x86-64 backends select a definition's convention from the canonical
`func->type->data.func.cc`; CALL lowering consumes the callee-derived
`instr->call_cc`. No backend may silently map an incompatible convention.
Platform decoration is selected from `ctx->abi`. See the ABI/CC descriptor tables in
`src/backend/x86/abi/x86_64_abi.c` (`anvil_x64_abi_desc_t x64_abi_descs[]`) and
`src/backend/x86/abi/x86_32_abi.c` (`anvil_x86_cc_desc_t x86_cc_descs[]` /
`anvil_x86_plat_desc_t x86_plat_descs[]`).

**x86 (32-bit) cdecl / stdcall / fastcall:**
- **cdecl**: all integer args on stack, caller cleans up (`ret`).
- **stdcall**: all integer args on stack, callee cleans up (`ret $N`).
- **fastcall**: first two integer args in ECX, EDX (`x86_fastcall_int_args`),
  remainder on stack, callee cleans up.
- Integer return: EAX (high half of a 64-bit pair: EDX).
- Platform decoration: ELF (no prefix), Mach-O (`_` prefix), Win32 COFF
  (`_name@N` for stdcall, `@name@N` for fastcall, applied at call sites).

**x86-64 SysV / Darwin / Win64 (selected via descriptor table):**
- **SysV / Darwin** integer args: RDI, RSI, RDX, RCX, R8, R9; float args:
  XMM0-XMM7; integer return RAX (high half RDX), float return XMM0. Darwin adds
  a `_` symbol prefix.
- **Win64** integer args: RCX, RDX, R8, R9; float args: XMM0-XMM3; 32-byte shadow
  space; positional arg slots (GPR/FPR share positions); integer return RAX,
  float return XMM0.

**ARM64 (AAPCS64):**
- First 8 integer args: X0-X7
- First 8 float args: D0-D7
- Return value: X0 (integer), D0 (float)
- Frame pointer: X29
- Link register: X30
- Stack pointer: SP (16-byte aligned)
- Scratch register: X16 (used for large offsets)

**ARM64 Backend Implementation Details:**

The ARM64 backend includes several important features for robust code generation:

1. **MachineIR Value Preservation**: Source IR values are lowered to typed MachineIR virtual registers. The shared allocator assigns physical registers and inserts spill loads/stores only when required.

2. **ABI Constraints**: Function parameters and returns are represented as fixed MachineIR registers (`x0`-`x7`/`d0`-`d7` and `x0`/`d0`), then copied into allocatable local vregs.

3. **Large Frame/Spill Offsets**: Uses scratch registers when an address is outside ARM64 immediate ranges:
   ```asm
   sub x16, x29, #512
   ldr x0, [x16]
   ```

4. **Very Large Stack Frames (>4095 bytes)**: Adjusts `sp` through `arm64_emit_add_offset`: the shifted 12-bit field
   and the low part when building the size would take two instructions, otherwise the size built in x16:
   ```asm
   ; 0x12350 bytes
   sub sp, sp, #18, lsl #12
   sub sp, sp, #848
   ```
   ```asm
   ; 5920 bytes: one instruction builds the size
   mov x16, #5920
   sub sp, sp, x16
   ```

5. **PHI and Switch Lowering**: PHI nodes are lowered into edge copies, including parallel-copy cycle handling. `switch` terminators with PHI-aware edge blocks: from four constant cases over a one-register selector, sorted runs (consecutive values with one destination as one unsigned range test) decided by a balanced tree of compares (`anvil_mir_lower_switch_tree`, shared by every lowerer); fewer cases, or a selector held in a register pair, a chain of compares.

6. **Type-Aware Load/Store**: Correct instruction selection based on type class and size (`ldr`, `ldrsb`, `ldrsh`, `ldrsw`, `strb`, `strh`, floating-point `ldr`/`str`).

**PowerPC 32-bit (System V):**
- First 8 integer args: R3-R10
- First 8 float args: F1-F8
- Return value: R3 (integer), F1 (float)
- Frame pointer: R31
- Link register: LR, saved via mflr/mtlr in the caller's LR save word by a
  frame whose code changes LR (every PowerPC ABI): a call that returns
  there, a runtime helper's call or the `bcl` of a 32-bit position-independent
  address; a frame of a function that calls nothing (or only as a sibling
  call) leaves LR alone
- Stack pointer: R1 (16-byte aligned)

**PowerPC 64-bit BE (ELFv1):**
- First 8 integer args: R3-R10
- First 8 float args: F1-F8
- Return value: R3 (integer), F1 (float)
- TOC pointer: R2 (must be saved/restored)
- Frame pointer: R31
- Link register: LR
- Stack pointer: R1
- Minimum frame: 112 bytes
- Function descriptors in `.opd` section

**PowerPC 64-bit LE (ELFv2):**
- First 8 integer args: R3-R10
- First 8 float args: F1-F8
- Return value: R3 (integer), F1 (float)
- TOC pointer: R2
- Frame pointer: R31
- Link register: LR
- Stack pointer: R1
- Minimum frame: 32 bytes
- No function descriptors (uses `.localentry`)

**SystemZ family linkage:**

z/Architecture under `ANVIL_ABI_SYSV` follows the Linux s390x ELF ABI
(`abi/elf64.c`, see [MAINFRAME.md](MAINFRAME.md)). The MVS linkage of the
HLASM implementation uses R1 address lists and a caller-owned
arena with chained save areas. It sets and clears the terminal parameter bit;
AMODE and RMODE come from the selected target descriptor. R11 is the stable
frame base, while R13 points to the outgoing save area.

This is an ANVIL convention with known native ABI gaps. It does not establish
GCCMVS interoperability or implement the IBM F4SA layout. Linkage entry/exit
code belongs to `systemz/abi/`; instruction, data and symbol printing belongs
to `systemz/asm/`. See [the implementation and manual comparison](MAINFRAME.md)
before extending or integrating this target family.

### Handling Return Values

**x86/x86-64:**
- Integer: EAX/RAX
- Float: XMM0 or ST(0)

**ARM64:**
- Integer: X0
- Float: D0 (double) or S0 (float)

**SystemZ arena convention:**
- Integer: R15 (31-bit targets: a 64-bit integer in R15 high, R0 low)
- Float: F0

### Aggregates by value in registers

A BYVAL argument or SRET result is a pointer in the IR.  Each lowerer
classifies its aggregate with its ABI module and moves the parts between
frame objects and registers through the shared helpers
(`common/aggregate_mir`): the callee's own copy of a BYVAL argument, filled
from the argument registers; the local object an SRET result in registers
lives in until RET loads it; at a call, the caller's object the result
registers are stored into, and the loads of a BYVAL argument's parts.  The
same classification answers `anvil_backend_ops_t.aggregate_register_parts`
(`anvil_agg_register_parts` turns a plan's parts into the hook's, 0 when a
part needs more than one access: an integer part of no natural size, or
not at its register's low-order end):

| ABI | Arguments | Results |
|-----|-----------|---------|
| x86-64 SysV, Darwin | up to 16 bytes, one GPR or XMM per eightbyte (`x64_classify_aggregate`) | the same, RAX/RDX, XMM0/XMM1 |
| x86-64 Win64 | 1, 2, 4 or 8 bytes in one GPR | the same, RAX |
| i386 SysV (Linux) | none (stack) | none (hidden pointer) |
| i386 Darwin, Win32 | none (stack) | 1, 2, 4 or 8 bytes in EAX[:EDX], a one-member float or double in ST(0) |
| AAPCS64 (Linux, Darwin) | an HFA of up to 4 members in v registers, else up to 16 bytes in 1 or 2 x registers | the same |
| PowerPC ELFv2 (ppc64le) | a homogeneous floating aggregate of up to 8 members in FPRs; else its parameter image of up to 8 doublewords in GPRs | up to 16 bytes in r3/r4, a homogeneous floating one in FPRs |
| PowerPC ELFv1 (ppc64) | the parameter image of up to 8 doublewords in GPRs, whole doublewords or an aggregate of 1, 2 or 4 bytes (right-justified) | none (hidden pointer) |
| PowerPC ELF32 (ppc32) | none (a reference to a copy) | none (hidden pointer) |
| SystemZ arena convention (MVS) | none (R1 address lists) | none |
| s390x ELF (Linux) | 1, 2, 4 or 8 bytes in one GPR (right-justified), a struct of one float or double in an FPR (`anvil_systemz_aggregate_register_parts`) | none (hidden pointer) |
| m68k SysV | none (stack) | 1, 2, 4 or 8 bytes in d0[:d1], a one-member float or double in fp0 where the FPU returns it, never through a union (`anvil_m68k_classify_aggregate`) |

Where the hook names parts, code generation preparation (doc/OPTIMIZATION.md)
copies the aggregate part by part between the target's object and one of
the function's own at each boundary and splits the latter, so the fields
reach the registers as scalars: a `{ int, int }` result on x86-64 is one
`shl`/`or` of its fields into RAX, a `{ double, double }` sum two `addsd`.
The target's objects are left with, in one block, a store of each part and
a load of it, which MachineIR forwards before allocation (below): they keep
no frame bytes.  An argument the registers do not hold (they ran out) still
travels in memory, copied from the function's object as before.

### Aggregates by value in memory

A BYVAL argument the caller leaves in its stack-argument area is the
caller's copy, which the callee owns.  The callee reads it there when the
function only reads the object (`anvil_memory_only_read`,
`src/analysis/alias.c`: every use of the parameter and of the addresses
computed from it is pointer arithmetic, a load's address, a block copy's
source, a block compare's operand or a call's by-value argument; a store,
another call argument, a phi, a compare or a conversion to an integer of
the address keeps the copy) and the area aligns it to its type (the
offset's alignment, at most the stack's).  The lowerer then gives the
parameter the address of an incoming frame slot
(`anvil_ir_byval_in_place`, `anvil_mir_add_incoming_slot`): it takes no
frame bytes, the shared slot layout places it at the printer's incoming
base (`anvil_mir_slot_rules_t.incoming_base`, where INCOMING_STACK_ARG
reads), and it is never private to the frame.  Neither it nor
INCOMING_STACK_ARG asks for a frame record (`anvil_mir_needs_frame_record`):
a function without a frame never moves the stack pointer, so the printers
read the area from it, at the offset the frame pointer would have had
(x86-64: `%rsp` with the frame bias of the `%rbp` slot it does not push, so the
SysV first stack argument is at `8(%rsp)`; ARM64: `sp` less the frame record's
16 bytes; PowerPC: `r1`, the caller's stack pointer, as the frame base
already is without a frame; i386 already addresses its frame from `%esp`
when it omits the frame pointer).
Nothing else writes the area: a function with by-value parameters makes
no sibling call (`anvil_func_frame_reusable`).  Otherwise the lowerer
copies the argument into an object of its own.

| ABI | Read in place |
|-----|---------------|
| x86-64 SysV, Darwin | an aggregate of the memory class, or one whose registers ran out |
| x86-64 Win64 | an aggregate of 1, 2, 4 or 8 bytes past the fourth argument (larger ones travel by reference) |
| i386 (Linux, Darwin, Win32) | every BYVAL argument whose offset aligns its type (a 4-byte-aligned area: up to 4-byte alignment, more when the offset happens to give it) |
| AAPCS64 (Linux, Darwin) | an aggregate of up to 16 bytes whose registers ran out (larger ones travel by reference) |
| PowerPC ELFv1, ELFv2 | an image wholly in the parameter save area past r10 that starts at the object's first byte (not a right-justified aggregate under 8 bytes on ppc64) |
| PowerPC ELF32 | none: a reference to a copy |
| SystemZ arena convention | none: the caller passes the address of its copy |

### Variadic prologues

A variadic callee whose ABI reads unnamed arguments from a register save
area homes, in its prologue (at the entry, or at the frame block when a
frameless prefix comes first), only the argument registers past the named
arguments: `va_arg` starts at the counters `va_start` sets and never reads
the earlier slots. Each `va_start` with a save area of its own has its own
homing (a function may call `va_start` again). Where the counters are
adjacent bytes or words, `va_start` stores them as one word or doubleword
(on x86-64 two 32-bit immediates are as short as one 64-bit constant and
its store, so they stay two stores).

| ABI | Save area | Prologue | `va_start` |
| --- | --- | --- | --- |
| SysV x86-64 (Linux, Darwin) | 176 bytes: 6 GPRs, 8 XMM | GPRs past the named ones; XMM past the named ones behind `testb %al, %al; je` (AL bounds the vector registers the caller passed) | `gp_offset` and `fp_offset` as two immediates |
| Win64 | the caller's 32-byte home area | RCX, RDX, R8, R9 past the named arguments | a pointer to the first unnamed slot |
| AAPCS64 (Linux) | 224-byte object: cursor, 8 GPRs, 8 Q | `stp` pairs from the first unnamed X and Q register, through one base register | `gr_offs` and `vr_offs` in one `str` |
| PowerPC 32-bit SVR4 | 96 bytes: r3 to r10, f1 to f8 | GPRs past the named ones; FPRs past the named ones behind `bne 1` (CR bit 6, which the caller sets when it passes floating-point arguments in FPRs) | both counters and the reserved halfword in one `stw` |
| PowerPC 64-bit ELFv1, ELFv2 | the caller's parameter save area | r3 to r10 past the named doublewords | a pointer into the area |
| i386, Darwin ARM64, SystemZ MVS | none: unnamed arguments are in memory (the MVS parameter list) | nothing | a pointer to the first unnamed argument |

## Register Allocation

All MachineIR backends share one allocator: a classic **linear scan** over typed
virtual registers, `anvil_regalloc_linear_scan_classes()` in
`src/machine/regalloc.c`. Each backend supplies per-register-class allocatable
pools (`anvil_regalloc_class_config_t`) plus separate scratch pools used by spill
materialization. A pool with `phys_regs` NULL is the registers 0 to
`num_phys_regs - 1`; every reader of a pool goes through
`anvil_regalloc_config_register`, and a test of membership in a whole pool
through `anvil_regalloc_config_has_register` (the allocator, the spill
materialization, the loop splitter, and `anvil_regalloc_config_mask`, the
set the scheduler's driver hands the scheduler).

Key design points to keep in mind when wiring up a new backend:

- **Clobbers are per instruction.** A call (or any instruction that destroys
  registers) carries a clobber mask per class
  (`anvil_mir_set_instr_clobbers`); registers a call preserves only in part
  (AAPCS64 v8-v15, PowerPC f14-f31 low halves) are declared in the class
  config. A value may keep a clobbered register only where it is not live
  across the clobber: the allocator records, from per-block liveness, the
  values live across each clobbering instruction, so a value redefined after a
  call (a hole in its interval) still uses a caller-saved register. Calls in
  cold blocks are split around first (`anvil_mir_split_around_cold_calls`), in
  the classes where no allocatable register survives them (a register the ABI
  preserves only in its low bits counts for a class whose values all fit
  them: Win64 xmm6 to xmm15 without 256-bit values, AAPCS64 v8 to v15
  without 128-bit ones, PowerPC f14 to f31 always, its vectors having their
  own class; one wider value anywhere in the function makes the class a split
  one): a value live across them is copied to a fresh vreg at the block's
  start and back after the last call, so its store and reload stay on the
  rare path.
- **Two-address classes.** A class config with `two_address` (a backend whose
  arithmetic overwrites its first operand: x86 GPR, and SSE without AVX; the
  VEX forms take a separate destination) makes a result prefer the
  register of a first operand that dies there and avoid the second operand's,
  which saves the printer's copy or temporary.
- **ABI registers are modeled as fixed vregs.** Incoming arguments and return
  values are pinned to the physical ABI registers via `anvil_mir_set_fixed_reg`,
  then copied into ordinary allocatable vregs (`ANVIL_MIR_OP_COPY`) before
  allocation. The allocator honors fixed assignments.
- **ABI extensions are facts.** An incoming integer argument or a call's
  result the ABI hands over extended carries it
  (`anvil_mir_set_vreg_extended`: the width and the sign), set by the
  lowering from the ABI descriptor, and an extension of it (or of a copy of
  it) to at most that width prints as a copy
  (`anvil_mir_isel_already_extended`). PowerPC: every ELF ABI extends
  integer arguments and results by their type's signedness, to 64 bits on
  ELFv1 and ELFv2 and to the word on ELF32 (`arg_extend_bits`,
  `result_extend_bits` in the ABI ops; the caller's extension of arguments
  and the callee's of results follow the same fields). ARM64: Darwin
  extends 8- and 16-bit arguments and results to 32 bits
  (`arg_extend_bits`, `result_extend_bits` in the ABI descriptor); AAPCS64 leaves the
  upper bits unspecified. x86 and x86-64: the psABIs leave them unspecified
  (compilers extend narrow arguments to 32 bits, but no rule requires it),
  so nothing is assumed. SystemZ: the MVS linkage passes arguments by
  address in a parameter list. A stack argument keeps its extension only
  where the ABI extends it through its slot: PowerPC, whose word read of a
  narrow stack parameter serves an extension of the same width and sign
  (`anvil_ir_abi_extend`); ARM64 Darwin places stack arguments at their
  own size, so only its register arguments arrive extended.
- **Printer temporaries are per instruction.** Registers a printer needs while
  expanding one instruction are declared on it (`anvil_mir_set_instr_scratch`)
  instead of being withheld from the pool: the allocator keeps that
  instruction's operands, result and the values live across it out of them,
  but for the register it forms its result in and the one it reads an
  operand from (`anvil_mir_set_instr_result_reg`,
  `anvil_mir_set_instr_operand_reg`, below).
- **Loops keep spilled values in free registers.** After the linear scan,
  `anvil_mir_split_around_loops` gives a value spilled for its whole life a
  register inside each loop with one free, copied on the loop's edges (see
  "Splitting around loops" above).
- **Spills are explicit.** `anvil_mir_materialize_spills()` rewrites the
  instruction stream with `SPILL_LOAD`/`SPILL_STORE` using the scratch pool; the
  target emitter turns those into real load/store instructions.
  `anvil_regalloc_allocate()` lets the spill scratch registers be part of the
  pool, reserving them only for a function whose reloads cannot otherwise be
  placed.

**Pools (x86-64 from its ABI descriptors; see each backend's tables):**

| Backend | Allocatable GPR | Allocatable FPR | Spill scratch (in the pool) |
|---------|-----------------|-----------------|-----------------------------|
| x86-64 SysV | r8, r9, rsi, rdi, r10, r11, rdx, rcx, rax, rbx, r12-r15 | xmm0-xmm13; with the EVEX forms also xmm16-xmm31 | r11, r10, rax; xmm8-xmm10 |
| x86-64 Win64 | r8-r11, rdx, rcx, rax, rbx, rdi, rsi, r12-r15 | xmm0-xmm3, xmm6-xmm15; with the EVEX forms also xmm16-xmm31 | r11, r10, rax; xmm13-xmm15 |
| x86 (32-bit) | ECX, EDX, EAX, EBX, ESI, EDI (bytes: EAX-EDX) | xmm0-xmm3, xmm5-xmm7, then xmm4 (x87: home slots) | EAX, ECX, EDX; xmm5-xmm7 |

> The x86-64 printer keeps two XMM temporaries outside the pool
> (`sse_temps`: xmm14/xmm15 SysV, xmm4/xmm5 Win64). The i386 SSE2 unit's
> temporaries (xmm4, and xmm7 for reductions) are in the pool, declared as
> scratch by the instructions that write them. With AVX-512 F, VL, BW and DQ
> (`x86_sse_evex`) the x86-64 pool takes xmm16 to xmm31 after the ABI's own
> (`x64_vector_pool`): neither ABI's table names them and both leave them,
> like the mask registers k0 to k7, to the callee (`call_fpr_clobbers` covers
> them; clang's CSR_64 and CSR_Win64 save none). i386 keeps eight: 32-bit
> mode encodes no more. Win64's callee-saved xmm6 to xmm15 keep only their low 128 bits across
> a call (`fpr_partially_preserved`, `fpr_preserved_bits` in the ABI
> descriptor): a YMM value live across a call takes another register or its
> spill slot, and the prologue saves 16 bytes of each. The emitter saves and
> restores every callee-saved register the function actually uses, spill
> reloads included.

## Handling Special Cases

### Division

Many architectures have special requirements for division:

**x86:**
```asm
; Signed division: EDX:EAX / operand
mov eax, dividend
cdq                 ; Sign-extend EAX into EDX
idiv divisor        ; Result in EAX, remainder in EDX
```

**S/370:**
```asm
; Division uses even-odd register pair
L     R3,dividend
SRDA  R2,32         ; Sign-extend R3 into R2:R3
D     R2,divisor    ; Quotient in R3, remainder in R2
```

### Comparisons

**x86:**
```asm
cmp eax, ebx
sete al             ; Set AL to 1 if equal
movzx eax, al       ; Zero-extend to full register
```

**ARM64:**
```asm
cmp x9, x10         ; Compare registers
cset x0, eq         ; Set X0 to 1 if equal, 0 otherwise
```

**S/370:**
```asm
CR    R2,R3         ; Compare registers
LA    R15,1         ; Assume true
BE    *+6           ; Skip if equal
SR    R15,R15       ; Set false
```

### Function Calls

**x86-64:**
```asm
; Call printf("Hello %d", 42)
lea rdi, [rel fmt]  ; First arg: format string
mov esi, 42         ; Second arg: integer
xor eax, eax        ; No vector args
call printf
```

**ARM64 (Linux):**
```asm
// Call printf("Hello %d", 42) - non-variadic style
adrp x0, fmt            // Load page address of fmt
add x0, x0, :lo12:fmt   // Add page offset
mov w1, #42             // Second arg: integer
bl printf               // Branch with link
```

**ARM64 (Darwin/macOS) - Variadic Functions:**
```asm
// Call printf("Hello %d", 42) - variadic args on stack
sub sp, sp, #16         // Allocate stack for variadic args
adrp x9, fmt@PAGE       // Load page address of fmt
add x9, x9, fmt@PAGEOFF // Add page offset
mov x0, x9              // First arg (fixed): format string
mov x9, #42             // Load variadic arg
str x9, [sp, #0]        // Store variadic arg on stack
bl _printf              // Branch with link (underscore prefix)
add sp, sp, #16         // Restore stack
```

**Note:** On Darwin/macOS ARM64, variadic function arguments (those after the fixed parameters) must be passed on the stack, not in registers. This is a key difference from Linux AAPCS64 where all arguments can go in registers.

**S/370:**
```asm
; Build parameter list in dynamic area
ST    R0,72(,R13)   ; Store first param address
ST    R1,76(,R13)   ; Store second param address
OI    76(R13),X'80' ; Mark last param
LA    R1,72(,R13)   ; R1 -> param list
L     R15,=V(FUNC)  ; Load function address
BALR  R14,R15       ; Call
```

### Sibling Calls

From `ANVIL_OPT_BASIC`, in a function whose frame a call may reuse
(`anvil_func_frame_reusable`: tail calls enabled with
`anvil_func_set_tail_calls`, not variadic, no parameter attributes, no
alloca, `va_start` or `stack_restore`), under an ABI whose descriptor says
`sibling_calls` (the backend's `anvil_backend_ops_t.sibling_calls` reads it;
`anvil_func_makes_sibling_calls`), a call whose result the function returns
unchanged becomes a jump after the epilogue. The shared lowering decides the
shape and each call lowering its convention:

- `anvil_ir_sibling_exit` (`src/backend/common/ir_lower.c`): the call passes
  no by-value or result-pointer aggregate, and the next instruction returns
  its result (or nothing). Codegen preparation (`return_after_calls`,
  `src/opt/codegen_prepare.c`) gave a block ending in such a call and a
  branch to a block of PHIs and a return a return of its own, dropping the
  merge block once nothing branches to it (`return c ? f(x) : g(x)`).
- `anvil_ir_sibling_args_fit`: the bytes its stack arguments store, plus what
  the callee may use besides them (`reserved`), fit the area the function's
  own caller provided (`incoming_stack_bytes`, recorded by the target's
  parameter lowering).
- `anvil_ir_finish_sibling_call`: marks the stack arguments and the call
  (`anvil_mir_set_instr_tail`) and adds the return (with the callee-popped
  bytes on i386), which the printers skip
  (`anvil_mir_isel_sibling_return`).

A sibling CALL defines nothing; the MIR verifier requires the return right
after it. Its stack arguments store into the function's own incoming area,
not an outgoing one (`anvil_mir_stack_args_reach` counts them; the outgoing
area does not). An argument already in its slot (defined only by the
`INCOMING_STACK_ARG` of the same offset) is neither loaded nor stored: the
MachineIR optimizer before allocation drops its CALL_STACK_ARG
(`anvil_mir_optimize_before_allocation`), and the load, now unread, goes
with the other dead values (an INCOMING_STACK_ARG is pure, as is every
incoming stack parameter nothing reads). Since the area is written by what
remains, incoming stack arguments are reloaded from spill slots, not from
the caller's area (`writes_incoming_args`, recomputed after the drop). On
PowerPC, whose ABIs have the caller extend a narrow integer argument
through its word (`arg_extend_bits`), a narrow stack parameter's word read
(`anvil_ir_record_incoming_word`) serves an argument or result extension of
the same width and signedness as it is (`anvil_ir_abi_extend`), so a narrow
argument passed on in place is not extended again. A function whose only
call is a sibling call needs no frame record of its own
(`anvil_mir_has_returning_call`, which also decides the outgoing area);
stack arguments that remain still do. The x86, ARM64 and PowerPC printers add a stack
argument's offset to its area's base through `anvil_mir_isel_stack_offset`,
which refuses a sum past INT32_MAX (the function then fails to print,
`sibling_call_regression` `check_offset_overflow`, which drives the m68k
and SystemZ printers too; the MVS forms read an incoming argument from
its parameter-list entry, indexed past the load's displacement); i386 without a frame
pointer and Win64 address the incoming area past their frame, whose bytes
the sum includes (`check_biased_offset`). Every printer sums and aligns
its frame (the save area, the slots, the outgoing area past a linkage area)
through `anvil_add_align_int`, which refuses a sum or a rounding past
INT_MAX before making it, as `anvil_mir_outgoing_area` does for the
outgoing area (`check_frame_sums`, on every printer: x86-64, i386, ARM64,
the PowerPC variants, m68k, the SystemZ MVS forms and Linux s390x; the
largest outgoing area an int frame holds, or a frame object of nearly
INT32_MAX bytes, the frame's other bytes then carrying it past INT32_MAX;
the MVS forms take the object alone, their parameter list being placed by
its entries' count; and every frame size in the last 256 bytes, with an
incoming argument's image moved through a scratch slot). What a printer
addresses past its frame stays within int as well: an incoming argument
through `anvil_mir_isel_stack_offset` at its site on x86, ARM64 and
PowerPC, a displacement past 32 bits refused on m68k, and on Linux s390x
the frame plus its 160-byte save area plus the incoming area's reach
(`anvil_mir_incoming_area_reach`: a VA_START's named stack bytes, a
sibling call's stack arguments, the incoming arguments and slots;
`check_incoming_reach`), checked once by `elf_prepare_frame`.
Those printers place a call's
instruction with `anvil_mir_isel_place_call`: after the epilogue for a
sibling call, in place otherwise. A function whose only call is a sibling
call needs no frame record (`anvil_mir_has_returning_call`, which also
decides the outgoing area). The SystemZ MVS printers make no sibling calls
and read a parameter through R1's parameter list; the Linux s390x form
stores a sibling call's stack arguments at the function's own incoming
offsets past the frame (below).
The printers restore the callee-saved registers and the frame, then jump:

- x86-64 (SysV, Darwin, Win64): `jmp f` (`f@PLT` under PIC), indirect
  `jmp *%r11`; Win64 prints `rex64 jmp *%r11`, as its unwinder takes a
  register jump for the end of an epilogue only with REX.W
  (`tail_jump_prefix` in the ABI descriptor). A call's convention is always
  the ABI's own (the printer refuses SysV under Win64 and the reverse).
- i386: `jmp f`; under PIC the GOT pointer is computed into `%eax` after the
  epilogue, then `jmp *f@GOT(%eax)` (the `call`/`pop` that find the GOT
  carry `.cfi_adjust_cfa_offset` wherever the CFA is ESP-based: there, and
  in every function without a frame pointer); an indirect target moves to
  `%eax` before the epilogue (`jmp *%eax`). The callee must pop as many bytes as the
  caller (`ret $n`), and a floating result (x87) is never left unreturned.
- ARM64 (AAPCS64, Darwin): `b f`, indirect `br x16`.
- m68k (Linux SysV): `jmp f`; an indirect target moves to `%a1` before the
  epilogue (`jmp (%a1)`), a register the call may change, which the
  epilogue does not restore. The caller pops the arguments, so any callee whose stack arguments
  fit the function's own area may follow; a frameless function stores them
  above its return address (`4+n(%sp)`), one with a frame above the saved
  frame pointer (`8+n(%fp)`).
- PowerPC 32 (SysV): `b f` when the callee needs no GOT pointer (computing
  it clobbers LR); indirect `mtctr` before the epilogue, then `bctr`.
- PowerPC 64 (ELFv1, ELFv2): `b f` to a function of the module that binds
  locally (`anvil_symbol_binds_locally`: not weak, not preemptible); a
  callee elsewhere needs the TOC restored after it (`bl f; nop`), so it
  keeps its call, as in GCC and clang, and so does an indirect one. A
  variadic callee writes its 64-byte save area: only where the function's
  own stack arguments show the caller provided that much (ANVIL's callers
  give ELFv1's parameter save area to variadic calls and calls with stack
  arguments only).
- Linux s390x (ELF): `jg f` after the `LMG` that restores the registers and
  the stack pointer; an indirect target waits in R1, neither an argument nor
  restored (`br %r1`). A call passing an argument in R6 keeps its call, as in
  GCC: R6 carries the fifth integer argument but is callee-saved, and the
  epilogue reloads it. The return address is saved only for calls that
  return to the function, and the epilogue bases an offset past a
  displacement on R14, which its `LMG` reloads, never on R1.

The policy follows the ABI, not the architecture. The SystemZ MVS linkage
makes none (`sibling_calls` false in `mvs_arena_31` and `mvs_arena_64`): it
passes parameters through a list addressed by R1 in the caller's storage and
chains save areas (R13), so a callee reusing the caller's save area would
overwrite the one the caller's own caller left. The Linux s390x ELF ABI
passes arguments in registers and a caller-provided area as the other ELF
ABIs do and makes them (`sibling_calls` in `elf64`). O0 and Og keep every
call.

### Frame Realignment

A frame slot aligned beyond what the callers keep at a call (an automatic
object aligned beyond its type, a by-value argument's copy aligned beyond
the stack) makes the prologue realign the frame.  The rule is one, in the
MachineIR layer: `anvil_mir_frame_realignment(mir, default_align)` returns
the largest alignment of a frame slot other than an incoming one where it
exceeds the stack alignment the shared lowering records on the function
(`anvil_mir_func_set_stack_alignment`, the descriptor's), else 0.  Frame
slots and that alignment exist before register allocation, so the allocator
(which keeps the registers the realigned frame needs out of the pool) and
the printer (which lays the slots out and prints the prologue) read the same
answer, whichever API entry drives them.  The frame is then two parts: what
the entry's stack pointer or frame pointer reaches (the saved registers, the
incoming arguments, the variadic save area, a sibling call's arguments)
stays addressed from there, and the frame's own slots and spills from a
base aligned to the realignment (`anvil_mir_layout_realigned_slots` on the
targets that address them from the end of an area of their own).  A register
that bases the realigned slots is out of the allocation pool, saved before the
prologue sets it, and a printer refuses MachineIR that writes it
(`anvil_mir_isel_pool_without` takes it out of the pool,
`anvil_mir_isel_save_frame_base` refuses the MachineIR and saves it; a slot is
addressed from the base unless it is an incoming one,
`anvil_mir_slot_is_own`). A frame object the shared aggregate helpers make (an
SRET result kept in registers, a by-value copy) is raised to 8 bytes or to the
stack's alignment where that is less (`anvil_agg_target_t.frame_align`), so
the raise alone never realigns; an aggregate aligned beyond the stack still
does. A target whose prologues realign states it with `max_stack_alignment`
returning `ANVIL_MIR_FRAME_ALIGN_MAX`, and its stack arguments must be placed
by words whatever their alignment, so a by-value argument aligned beyond the
stack reaches its callee in a copy (`value_fits_stack` checks against the same
limit). What each linkage states and prints:

- **i386** (every platform: Linux and Darwin keep 16, Win32 4, as MSVC's
  callers): the frame keeps EBP (`x86_keeps_frame_pointer`); the prologue
  allocates the saves below EBP, then `andl $-A, %esp` and the slots' area,
  a multiple of A, with the outgoing arguments at its bottom.  The slots are
  addressed from ESP (`x86_gas_t.slot_reg`), or from ESI
  (`X86_32_REALIGN_BASE`, out of the pool and saved) where a dynamic
  allocation moves ESP; EBP's `leave`-style epilogue restores the stack.
- **m68k** (`anvil_m68k_abi_t.realign_base_reg`, a5): `link` allocates the
  saves below a6; the prologue then lowers the stack pointer by the slots'
  area and rounds it down through d0 (kept across in the area), copying it
  to a5, which addresses the slots and spills; `unlk` restores the stack.
- **Linux s390x** (`systemz_abi_ops_t.realign_entry_reg` R13): after the STMG
  into the caller's save area, R13 keeps the entry's stack pointer (the
  call-frame record's register from there on), the prologue lowers R15 by the
  frame and the saved FPRs and clears its low bits with `NILL`; the FPRs are
  saved just below the entry's stack pointer and the register save area,
  incoming and variadic arguments and a sibling call's stack arguments are
  reached from R13 (`elf_entry_base`); the LMG restores both.
- **MVS arenas**: R11, the frame's base, is R13 rounded up to the alignment
  (`systemz_mvs_emit_frame_base` through `systemz_emit_round_up`, the one
  round-up of the family: `LA`, which never interrupts, then `NILL` on the
  64-bit form or a shift pair on the 31-bit ones, no literal; `AGHI` adds
  where the linkage masks the fixed-point overflow, and in 64-bit registers
  outside AMODE 64, where `LA` would not write the high half; the rounding
  down is `systemz_emit_align_down`), `frame_size` covers the distance, and
  the save-area chain is stored from R13 in the prologue and from its back
  pointer after a dynamic allocation (`systemz_mvs_save_area`).
- **MVS and z/OS OS linkage** (`realign_entry_reg` -1): the frame starts at
  the caller's NAB rounded up to the alignment (`systemz_emit_round_up` in
  `os_emit_prologue`), and R13, which bases the whole frame, is set from it,
  so no register leaves the pool and nothing is addressed from an entry
  register; the 64-bit caller's forward chain (its NAB) then lies below the
  frame, which the back chain links (doc/MAINFRAME.md, "The OS linkage of MVS
  and z/OS").

x86-64, ARM64 and the PowerPC family do not realign: their ABIs keep 16
bytes at every call, and an object aligned beyond that is refused (REVIEW
R470).

Windows grows a thread's stack by one guard page, committed when it is
touched, so code must not move the stack pointer a page or more below what it
last touched. Win64 probes before it moves RSP (`x64_emit_stack_probe`). Win32
i386 does the same (the object format's `stack_guard_page`, a page on COFF and
0 on ELF and Mach-O, drives both): a frame that may lower ESP by a page or
more (its size, plus the realignment and the realigned area where it realigns)
touches every page down to that bound before the prologue moves ESP, from the
top, with EAX pushed and popped around the loop (so a shrink-wrapped frame
block keeps it) and ESP unchanged until then; a dynamic allocation lowers ESP
a page at a time, touching each, then by the rest, touching its end (the
`x86_gas_t.stack_probe` hook, which then moves the stack pointer itself).

### Atomics

Every backend lowers an atomic operation through `anvil_ir_lower_atomic`
(`src/backend/common/ir_lower_instr.c`): one MIR ATOMIC instruction with the
operands as uses and the result as its definition. A value the target keeps in
a register pair (`pair_type`: a 64-bit value on i386, 32-bit PowerPC and the
31-bit SystemZ forms) is refused there with one error ("atomics on values wider
than a register"), and the backend's `atomic_is_lock_free` says no for its size
(R107). m68k takes its pairs and, without `cas`, its read-modify-writes to the
run-time library's routines before that point.

- x86-64, i386: `lock xadd`, `xchg`, `lock cmpxchg` (a loop for and/or/xor
  whose old value is read); a read-modify-write whose result nothing reads is
  one `lock add/sub/and/or/xor`. i386 refuses 64-bit atomics (a
  `cmpxchg8b` loop is open); its loop forms each new value in EBX
  (`atomic_temp`), the loop's printer scratch (`x86_printer_gpr_scratch`,
  `x86_gas_atomic_loops`): the allocator keeps no value there across the
  loop and the prologue saves EBX with its unwind rule (a push, or a store
  below EBP), so an unwinder stopped inside the loop finds the caller's EBX
  in its slot (`atomic_regression` `check_i386_ebx_unwind`).
- ARM64: with `ANVIL_FEATURE_ARM64_ATOMICS` (ARMv8.1 LSE) `ldadd`, `ldclr`
  (and of the complement), `ldeor`, `ldset`, `swp` and `cas`, a subtract as
  `ldadd` of the negation, with the `a`/`l`/`al` suffix the order asks;
  acquire loads are `ldapr` with `ANVIL_FEATURE_ARM64_RCPC`, else `ldar`.
  Without LSE, `ldaxr`/`stlxr` loops.
- PowerPC: `lwarx`/`stwcx.` (`ldarx`/`stdcx.` on 64-bit) loops with
  `sync`/`lwsync`/`isync`.
- SystemZ (`asm/atomic.c`, one printer for both syntaxes, every form and
  linkage: R14, R0 and R1 are free between calls under each, and the OS
  linkage allocates the arena's registers and R11):
  loads and release stores are the plain aligned access; a sequentially
  consistent store or fence ends with `BCR 14,0` where the CPU has the
  fast-BCR-serialization facility (`ANVIL_FEATURE_ZARCH_FAST_SERIAL`, z196),
  else `BCR 15,0`, and a fence right after such a store or fence in its block
  adds none. A word or doubleword is `CS`/`CSG` (a loop for a computed new
  value; the exchange too), or with `ANVIL_FEATURE_ZARCH_INTERLOCKED` (z196)
  `LAA`/`LAAG` (`LAAL`/`LAALG` where the linkage leaves the fixed-point
  overflow unmasked, as MVS does), a subtraction adding the negation, and
  `LAN`, `LAO`, `LAX`. A byte or halfword works on its aligned word: R14 its
  address, R1 the field's bit offset (big-endian), the operand shifted to the
  word's top and down by the offset, `CS` replacing the field alone (a mask
  for an add, subtract or exchange, which may carry into or replace the
  field's bits), a compare retrying while only the other fields changed;
  with the interlocked-access facility 1, AND, OR and XOR are `LAN`/`LAO`/`LAX`
  on the word, and with facility 2 (`ANVIL_FEATURE_ZARCH_INTERLOCKED2`,
  zEC12) one of a constant whose result nothing reads is `NI`/`OI`/`XI` on the
  byte (the constant registerless, `systemz_atomic_takes_immediate`). The
  field's shifted operand, mask and new value live in R5, R4 and R3, the
  instruction's declared scratch (`systemz_declare_atomic_scratch`,
  `systemz_atomic_scratch`). The field's old value is extended through the
  whole register as a narrow load of it would be
  (`systemz_emit_narrow_result_extension`), so an extension reading it prints
  nothing more. The 31-bit forms refuse 64-bit atomics (a `CDS` on an
  even/odd pair, R107). `atomic_regression` checks the forms per CPU
  model, syntax and linkage, `condition_flags_regression` that a compare's
  readers after one test again, and `tests/run_qemu.py --arch=s390x` runs the
  atomic runtime (every width at every aligned offset, bytes and halfwords
  signed and unsigned) for the z900, z10, z196 and zEC12.

### Writeback Addressing

PowerPC's update forms (`lwzu`, `stdu`, ...) and ARM64's pre- and
post-indexed accesses (`ldr x, [p, #k]!`, `ldr x, [p], #k`) fold an add of a
constant to a base register into the next access through it, or an access
into the next add to its base. Both printers find that access with one scan,
`anvil_mir_isel_next_gpr_access` (`src/backend/common/mir_isel.c`): the next
instruction reading or writing a general register in the block, stopping at
calls, clobbers and printer scratch; a value occupies the register when
`anvil_mir_isel_holds_gpr` says so (a registerless one occupies none), the
test ARM64's pending folds also use. The base must hold its whole address
(`anvil_mir_isel_whole_address`): a register holding only a global's high
part, whose accesses add the low part as their displacement
(`anvil_mir_isel_low_part`), is never written back, and ARM64's `ldp`/`stp`
pairing asks the same. For the writebacks the check is defensive: a value
holding a low part has only accesses as readers, so no in-place add of its
register can follow or precede them while it is live. x86 and SystemZ have no base-register writeback
addressing, so they do not use it.

## Testing Your Backend

### Unit Tests

Create test cases for each instruction type:

```c
void test_add(void) {
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_MYARCH, NULL);
    
    anvil_module_t *mod = anvil_module_create(ctx, "test");
    // Create add function...
    
    char *output = NULL;
    anvil_module_codegen(mod, &output, NULL);
    
    // Verify output contains expected instructions
    assert(strstr(output, "add") != NULL);
    
    free(output);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}
```

### Integration Tests

Test complete programs:

```c
void test_factorial(void) {
    // Generate factorial function
    // Assemble output
    // Link and run
    // Verify result
}
```

## ARM64 Backend Implementation Notes

The ARM64 backend has several important implementation details:

### MachineIR Value Preservation

ARM64 is the reference MachineIR backend. It does not use the old
stack-slot-for-every-SSA-value strategy. Instead, lowering creates typed virtual
registers, marks ABI registers as fixed where needed, runs shared copy
coalescing and linear-scan allocation, and materializes spills only for values
that cannot stay in physical registers.

### Large Stack Frame Support

ARM64 addressing has immediate range limits. For larger local, spill, incoming
argument, or memory offsets, the emitter builds the address in the scratch
register x16 (`arm64_emit_add_offset`):

```c
sub x16, x29, #2, lsl #12
ldr x19, [x16]
```

### External Function Calls

Direct calls carry a symbol in MachineIR and emit `bl`. Indirect calls carry a
target register; ARM64 legalizes that target to fixed `x16` and emits `blr x16`:

```asm
bl puts
blr x16
```

### Type-Aware Load/Store

Use correct instruction variants based on type size:

| Type | Load | Store |
|------|------|-------|
| i8/u8 | `ldrb w0` | `strb w9` |
| i16/u16 | `ldrh w0` | `strh w9` |
| i32/u32/f32 | `ldr w0` | `str w9` |
| i64/u64/f64/ptr | `ldr x0` | `str x9` |

### Parameter Lowering

Incoming register arguments are modeled as fixed MachineIR vregs and copied into
normal local vregs before allocation. Additional arguments are represented with
`ANVIL_MIR_OP_INCOMING_STACK_ARG`. Darwin variadic arguments after the fixed
parameter list are forced to outgoing stack slots during call lowering.

### Array Stack Allocation

When allocating arrays via `ANVIL_OP_ALLOCA`, the backend must calculate the correct size based on the pointee type:

```c
static int arm64_type_size(anvil_type_t *type)
{
    if (!type) return 8;
    
    switch (type->kind) {
        case ANVIL_TYPE_I8:
        case ANVIL_TYPE_U8:
            return 1;
        case ANVIL_TYPE_I16:
        case ANVIL_TYPE_U16:
            return 2;
        case ANVIL_TYPE_I32:
        case ANVIL_TYPE_U32:
        case ANVIL_TYPE_F32:
            return 4;
        case ANVIL_TYPE_I64:
        case ANVIL_TYPE_U64:
        case ANVIL_TYPE_F64:
        case ANVIL_TYPE_PTR:
            return 8;
        case ANVIL_TYPE_ARRAY:
            return type->data.array.count * arm64_type_size(type->data.array.elem);
        case ANVIL_TYPE_STRUCT:
            /* Sum of field sizes */
            int size = 0;
            for (size_t i = 0; i < type->data.struc.num_fields; i++) {
                size += arm64_type_size(type->data.struc.fields[i]);
            }
            return size > 0 ? size : 8;
        default:
            return 8;
    }
}

/* In arm64_emit_func first pass: */
if (instr->op == ANVIL_OP_ALLOCA) {
    int size = 8;
    if (instr->result && instr->result->type && 
        instr->result->type->kind == ANVIL_TYPE_PTR &&
        instr->result->type->data.pointee) {
        size = arm64_type_size(instr->result->type->data.pointee);
    }
    arm64_add_stack_slot_sized(be, instr->result, size);
}
```

### Global Variable Access (macOS vs Linux)

The backend must use different relocation syntax for global variables:

**Linux (ELF):**
```asm
adrp x9, counter
ldr w0, [x9, :lo12:counter]
str w9, [x10, :lo12:counter]
```

**macOS (Mach-O):**
```asm
adrp x9, _counter@PAGE
ldr w0, [x9, _counter@PAGEOFF]
str w9, [x10, _counter@PAGEOFF]
```

The ABI descriptor spells both parts (`arm64_abi_desc_t.symbol_page`,
`symbol_page_offset`: `"%s"`/`":lo12:%s"` on Linux, `"%s@PAGE"`/`"%s@PAGEOFF"`
on Darwin); `mir_emit_symbol_addr` prints the page and, unless every access
takes the page offset itself (`anvil_mir_isel_low_part`), the `add`. A symbol
reached through the GOT goes through the ABI's `emit_symbol_got` hook.

## x86 / x86-64 Backend Implementation Notes

Both x86 backends follow the ARM64 MachineIR contract
(`anvil_<arch>_lower_func_to_mir` -> `..._verify_mir_legal` ->
`..._regalloc_mir` -> `..._emit_mir_abi`). Implementation-specific details:

### Multi-ABI selection (x86-64)

The descriptor struct `anvil_x64_abi_desc_t` and table `x64_abi_descs[]` in
`abi/x86_64_abi.c` hold one entry per ABI (SysV, Darwin, Win64) with argument
register sequences, return registers, shadow-space size, symbol prefix, and
register pools. Function-type construction resolves the active ABI to
`ANVIL_CC_WIN64` or `ANVIL_CC_SYSV`; lowering consumes that canonical value.
A SysV/Darwin aggregate of up to 16 bytes travels one register per eightbyte
that holds data (`x64_classify_aggregate`): an eightbyte of padding alone
(NO_CLASS, an over-aligned member's) takes none, as GCC and Clang pass it.
The shared homogeneous-float rule (`anvil_abi_homogeneous_float`, AAPCS64
HFAs, ELFv2, the i386 x87 return) counts a record only when its base
elements cover every byte: padding makes it an ordinary aggregate. A SysV
aggregate takes registers when the classes it uses have room, whatever the
other class has left (`x64_assign_aggregate`). Where an aggregate aligned
to 16 or more sits on 16 in the argument area (the SysV overflow area,
`x64_aggregate_stack_align`; AAPCS64's stack, `arm64_aapcs64_stack_align`;
the PowerPC64 parameter save area, the plan's `slot_align`, 8 for an ELFv2
homogeneous aggregate as Clang places it),
`va_arg` reads it there: the shared cursor (`common/va_cursor`) aligns by
the same rule (`aggregate_align`), and a copy `va_arg` builds is aligned
as the type; `va_arg` of an aggregate taken from registers leaves the
overflow pointer as it was. An ELFv2 homogeneous aggregate split between
the last FPRs and memory keeps, in its first memory doubleword, the bytes
the FPRs delivered. A `va_list` that counts the registers each class has
taken (PowerPC 32, s390x) is read by one expansion,
`anvil_va_save_area_next` (`common/va_cursor`), from the ABI's rules.
`make test-aggregate-abi` checks these, and records without over-alignment
as unnamed arguments (`anvil_va_records`), against the platform compiler in
both call directions (on ppc32, past the GPRs, only Clang calling ANVIL:
Clang's own va_arg fails there). Darwin ARM64, whose
`va_arg` takes an aggregate by value as its caller passes it (an HFA of any
size, `darwin_aggregate_by_value`) and shares its caller's alignment, is not
run here.

### Multi-convention selection (x86 32-bit)

`x86_cc_descs[]` covers cdecl, stdcall, and fastcall; `x86_plat_descs[]` covers
ELF / Mach-O / Win32 COFF decoration. The emitter consumes the canonical
function-type CC for the
convention (register args, callee `ret $N` cleanup) and `ctx->abi` for platform
decoration. Stack cleanup bytes are computed by `x86_compute_ret_pop()`.

### 64-bit integers on x86 (32-bit)

`i64`/`u64` are legalized into **lo/hi register pairs** (little-endian) by the
shared `common/wide_mir` legalizer: arithmetic, shifts, compares, conversions,
PHIs and selects. Multiplication, division, variable shifts and floating
conversions call the libgcc helpers with cdecl; results come back in EDX:EAX
(`RET_VALUE_PART` / `CALL_RESULT` carry the high word).

### Narrow integers on x86 (both widths)

Writing a byte or word register merges into the register's old value: the
instruction depends on the register's last writer (and some models add a
merge micro-op), where a 32-bit write replaces the whole register (zeroing
the upper half on x86-64). So both printers compute integer operations,
copies and left shifts narrower than 32 bits at 32 bits
(`X86_GAS_OPERATION_BYTES`, `x86_gas_operation_bytes`; the low bytes are
the same); right shifts keep their own width, which brings the upper bits
down. On x86-64 a narrow value reloads extended (`movzbl`/`movsbl` from its
own-sized spill slot; i386's slots are 4 bytes, reloaded by `movl`),
x86-64's byte and word division moves its dividend at 32 bits (`movsbl`/
`movzbl` into EAX, which is AX for `idivb`/`divb`; `movl` before `cwtd`),
takes a byte remainder out of AH (`movzbl %ah, %eax`) and copies its result
at 32 bits, and a variadic call's count of vector registers is
`xorl %eax, %eax` when zero. A narrow atomic loads extended (`movzbl`,
`movsbl`), extends its result from the locked instruction's own register
(`xaddb %cl` then `movsbl %cl`) and computes the compare-exchange loop's
operation at 32 bits; only `xaddb`, `xchgb` and `cmpxchgb` themselves
write byte registers. Stores and compares keep the narrow width
(they write no register); an AND read only by a test is `testl` with its
mask, which lies within the narrow bits. A 16-bit immediate carries the
operand-size prefix, which changes the instruction's length and stalls the
predecoder of some Intel cores (Agner Fog, "The microarchitecture of Intel,
AMD and VIA CPUs": 6 cycles on Core 2 and Nehalem, 2 to 3 from Sandy
Bridge to Skylake, 3 on Ice Lake and Tiger Lake). The model's tuning
(`x86_tuning_length_changing_prefixes`, `x86_tuning.c`, read through the
MIR's CPU model) says which instructions stall: arithmetic and compares
whose immediate is outside imm8 (`X86_LCP_ARITHMETIC`), and `movw $imm`
(`X86_LCP_MOVE`, P6, Core 2 to Westmere, Ice Lake, Tiger Lake and Rocket
Lake, whose core is Ice Lake's; moves do not stall from Sandy Bridge to
Skylake). Where it stalls, the constant of a 16-bit compare (`cmpw`, the
printed immediate after the c + 1 rewrite, which is skipped where c + 1
would stall and c would not: `x u> 127` stays `cmpw $127`), a 16-bit memory
update (`addw`, ...) or store comes from a register, a storage compare
through an extension (`zext(load u16) u< 1000`) loads extended and compares
at 32 bits, and the `compare_immediate` hook answers the same
(`x86_tuning_compare_stalls`). The generic x86-64 levels stall on both
(GCC's generic tuning avoids such moves, `X86_TUNE_LCP_STALL`); Pentium 4,
the Atom line, AMD and Alder Lake and later Intel cores, which Fog does not
measure, on neither. A narrow operation computed at 32
bits leaves flags about 32 bits: a narrow compare with zero after it stays,
and a carry chain (`adc`, `sbb`) takes only operations of 32 bits or more,
on both widths. Open:
an extension whose upper bits nothing reads stays (`zext`, `zext`, `add`,
`trunc` of two bytes is two `movzbl` and an `addl`, where one `leal` does:
demanded bits, REVIEW R43).

### Loads that zero-extend (every target)

Which loads and reloads leave a register zero above the value's width is a
fact of the forms each printer prints, so each states it in the hook it
passes to `anvil_mir_isel_facts_build` and `anvil_mir_isel_mark_registerless`
(`anvil_mir_isel_load_zero_extends_fn`); the shared known-zero widths read
it, and an extension of such a value prints as a copy.  The hook is asked
after the facts' readers (`anvil_mir_isel_low_bits_only`) are known.

| Target | Loads | Reloads |
| --- | --- | --- |
| x86-64 | unsigned: `movzbl`, `movzwl`, `movl`, `movq` | unsigned, at the slot's width: narrow ones by `movzbl`/`movzwl` |
| i386 | unsigned: `movzbl`, `movzwl`, `movl` | 32 bits only: a narrow value's 4-byte slot reloads with the bits above it |
| ARM64 | unsigned: `ldrb`, `ldrh`, `ldr w` | every slot no wider than the value (`ldrb`, `ldrh`, `ldr` of the slot's size) |
| PowerPC | unsigned: `lbz`, `lhz`, `lwz` | every slot no wider than the value (`lbz`, `lhz`, `lwz`) |
| SystemZ | unsigned: `L`, `LG`, `LLGC`, `LLGH`, or `IC` into a cleared register, `LH` then `N` (see below) | as loads: the same clearing and mask |

A signed load is never claimed (it sign-extends); on ARM64 and PowerPC a
reload is, whatever the value's sign, as it zero-extends.  SystemZ
prints a narrow load or reload without its clearing `XR` or its `N` when
every reader needs only the value's bits, and claims nothing then; its
widths count within the low 32 bits (`systemz_extend_form`: the 64-bit
models' 32-bit forms keep the upper half, so a word's extension to 64 bits
always prints).

### Byte registers on x86 (32-bit)

ESI and EDI have no 8-bit sub-register on 32-bit x86 (only EAX/ECX/EDX/EBX do,
per `x86_reg_has_byte()`). Byte stores and byte casts of a value living in
ESI/EDI are routed through a byte-addressable scratch register (`movl` into
EAX/ECX, then use `al`/`cl`). Byte/word loads use `movzbl`/`movsbl` writing a
full 32-bit destination and need no fixup.

## m68k Backend Implementation Notes

`src/backend/m68k/` targets the Motorola 68000 family and ColdFire under the
Linux m68k SysV convention (GCC's `m68k-linux-gnu`; `abi/sysv.c`): every
argument on the stack in 4-byte words, results in d0 (d0:d1), pointers in a0
and d0, floating results in fp0 with a 68881-family FPU and as their image in
d0 (d0:d1) on ColdFire and without an FPU (on ColdFire's FPU a float moves
with `fmove.s` between d0 and a floating register, a double through a frame
object, `anvil_ir_fp_to_words`), small aggregates in d0:d1 and
others through the hidden pointer in a1; d2-d7, a2-a6 and fp2-fp7 survive
calls.  The psABI aligns every scalar wider than a byte to 2
(`anvil_arch_info_t.max_scalar_align`, `wide_scalar_align`) and the stack to
4: a frame holding an automatic object or a by-value argument's copy
aligned to more realigns ("Frame Realignment"), up to a page.  Output is GAS's
Motorola syntax (`asm/gas.c`), with `.L` local labels and `%`-prefixed
registers; the frame is `link`/`unlk` on a6, the callee-saved registers
saved with `movem.l`, a function's floating constants in its own literal
pool.  Branches are GAS's `jCC`/`jra` forms, which GAS relaxes to the reach
each needs (`bcc.l` on the 68020 and later and the 5475, an inverted short
branch around `jmp` where there is none, as on the 68000 and the 5206), so the backend
measures no branch reach (`branch_reach.h`).

Data registers hold what only they can (bytes and words, the results and
sources of the logical, multiply, divide and shift instructions, compares):
the printer marks those values narrow (`anvil_mir_set_narrow`) and the
allocator keeps them in d0-d7 (`narrow_regs`); pointers and other words may
take a1-a5 as well.  A value a load or store takes as its address, and the
copies, sums and steps linked to it, prefers an address register and every
other value a data register (`anvil_regalloc_class_config_t.base_regs`, the
address registers).  a0 is the printer's address register for a base
still held in a data register, d1 the second register of `divsl.l`, `mulu.l` pairs and
scaled `alloca`, fp1 the conversions' truncation register.  A multiply by a
constant power of two is a shift on every model (`anvil_mir_isel_mul_form`;
`lsl.l` counts of at most 8 per instruction).  An operand's text, symbol
names included, holds 512 bytes: a longer one fails the function with an
error instead of being cut.

Each CPU model (`anvil_cpu.h`, `cpu_table.c`) chooses these forms by its
features:

| Model | Integer multiply / divide | Byte extension | Floating point | Atomics | High product, `fsqrt` |
|---|---|---|---|---|---|
| 68000, 68010 | `muls.w` for a product whose result is 16 bits; `__mulsi3`, `__divsi3`, `__modsi3`... | `ext.w` + `ext.l` | soft float (libgcc) | `__sync_*_N`, `__atomic_*_8` | none, none |
| 68020, 68030 | `muls.l` (immediate factor), `divs.l`, `divsl.l` | `extb.l` | 68881/68882: `fadd.x`..., rounded to float or double through the frame's rounding slot | `cas`, `__atomic_*_8` | `mulu.l`/`muls.l` pair, `fsqrt.x` |
| 68040 | as 68020 | `extb.l` | `fsadd`/`fdadd`... | `cas`, `__atomic_*_8` | pair, `fdsqrt`/`fssqrt` |
| 68060 | as 68020 (no 64-bit product) | `extb.l` | `fsadd`/`fdadd`... | `cas`, `__atomic_*_8` | none, `fdsqrt`/`fssqrt` |
| CPU32 | as 68020 | `extb.l` | soft float | `__sync_*_N`, `__atomic_*_8` | pair, none |
| ColdFire 5206 (ISA_A) | `muls.l` (factor in a register); `__divsi3`... | `extb.l` | soft float | `__sync_*_N`, `__atomic_*_8` | none, none |
| ColdFire 5208 (ISA_A+) | `muls.l`, `divs.l`, `rems.l` | `extb.l` | soft float | `__sync_*_N`, `__atomic_*_8` | none, none |
| ColdFire 5475 (V4e, ISA_B) | as 5208 | `mvs.b`/`mvz.b` | double-only FPU: `fsadd.d`/`fdadd.d`..., constants through a0 | `__sync_*_N`, `__atomic_*_8` | none, `fdsqrt.d`/`fssqrt.d` |

Addresses take the forms every model shares: `(d16,An)`, `(d8,An,Xn.l)`, and
`(An)+`, where an access through An with no displacement is followed in its
block by an in-place add of the access's size to An before anything else
touches An (`m68k_post_increment`; the add then prints nothing, and loops
advance their pointers this way: `address_increments` is
`ANVIL_ADDRESS_POST_INCREMENT`, so `loop_strength.c` turns `base[i]` into a
pointer stream advanced after its last access, where the index does not
fold).  The index is scaled by 2 and 4 where the CPU scales
(`ANVIL_FEATURE_M68K_SCALED_INDEX`: the 68020 and later, CPU32, ColdFire)
and by 8 where it also has `ANVIL_FEATURE_M68K_SCALED_INDEX8` (not the
ColdFire 5206 and 5208, whose cores lack an FPU): the descriptor's
`index_scale_features`, which the passes and the MachineIR address hook
(`anvil_m68k_address_mode`) read alike.  The 68000 and 68010 scale by a
shift, so their loops advance pointers instead.  `-(An)` is unused: the
streams advance after their accesses.  So that a pointer a loop advances by
a constant (`p + 1` into a PHI) stays after the accesses through it, the
shared lowering adds it where the IR placed it on a target with
post-increment accesses only (`steps_in_place` in `ir_lower.c`), instead of
in the edge's copies, where only a pre-increment access after it could take
it.  ColdFire also lacks byte and
word arithmetic (operations work on whole registers), memory-to-memory
forms other than `move`, and the memory-indirect addressing of the 68020;
the printer emits none of these, and since ColdFire's FPU addresses no
indexed operand (GCC never gives it one; GAS takes some forms but refuses
`fmove.s` to one), a floating value loaded from or stored to an indexed
address has its address computed into a0 first (`m68k_fpu_memory`).
A zero stored is `clr` on the 680x0 (ColdFire stores no immediate and
stores a register), except to a volatile location: the 68000's `clr` reads
its operand before writing it, so there it is `move.<size> #0`
(`m68k_store_to`).

A load read once by the next add, subtract, `and` or `or` of a long (into a
data register for the logical ones) or floating operation shortly after
(`anvil_mir_isel_load_operand`) is that instruction's source operand
(`add.l (a1)+,d0`, `fmul.s 0(a2),fp2`), unless its address needs a0 first
or, on ColdFire's FPU, has an index (`m68k_fold_load`).  A floating
subtraction whose result has its subtrahend's register (the allocator avoids
it, `avoid`) negates that register and adds (x - y is x + (-y) in IEEE 754,
the negation exact); a division there takes the divisor from the stack.  The condition codes
of the last instruction that set them from a data register (a move, load,
add, subtract or logical operation into it; `adda`, `suba`, `lea` and
`movea` leave them alone, `m68k_printed_keeps_flags`; a store sets them from
the data register it stores) decide an `==` or `!=` compare of that register with
zero; the target's `anvil_mir_keeps_flags_fn`, `m68k_keeps_flags`, keeps them
across moves into an address register and the FPU's moves only, since `move`
sets N and Z from whatever it moves, a spilled address register's store
included, which then prints nothing (`anvil_print_flags_take`); other compares
with zero are `tst.l`.  A byte or word load whose readers need only its own
bits (`anvil_mir_isel_low_bits_only`: stores, truncations, `==`/`!=` tests
with zero, extensions only so tested) is a plain `move.b`/`move.w`, without
its extension or mask, an extension of it only tested with zero
(`anvil_mir_isel_zero_tested_only`) a copy, and the tests read its bytes
(`tst.b`, or the load's or store's own flags: `m68k_unextended_values`), so
`while ((*d++ = *s++))` is `move.b (a2)+,d0`, `move.b d0,(a1)+` and `jne`.  The 68881 computes in extended
precision: each result is stored to the frame's rounding slot at its own
width and reloaded, so a float or double holds a value of its own format
(FLT_EVAL_METHOD 0; rounded twice, first to extended precision); where the
FPU rounds in the instruction (68040, 68060, 5475) an integer converted to
float, which `fmove.l` leaves at the FPU's precision, is rounded by
`fsmove`.  A floating result a call returns in fp0 is rounded the same way
(`fsmove`/`fdmove`, or the rounding slot) before anything reads it: GCC's
68881 code, libgcc's `__floatdidf` among it, returns it in extended
precision.  GCC's C99 mode evaluates in extended precision on the 68881
models (FLT_EVAL_METHOD 2), so its results can differ: the MCC execution
suite compares with `-fexcess-precision=fast` there.

The 68000, 68010 and CPU32 raise an address error on a word or long access at
an odd address; the 68020 and later and ColdFire do not
(`ANVIL_FEATURE_M68K_UNALIGNED`, `anvil_arch_info_t.aligned_access_bytes`
is 2 on the others).
The psABI keeps every scalar wider than a byte 2-aligned, so the backend's
own word accesses are to aligned addresses; the block memory operations'
expansion keeps its accesses wider than a byte even, its loops checking
unaligned ranges when they run (doc/IR.md, "Block Memory Operations");
by-value aggregates of alignment 1 the backend reads
and writes in words: on the models without the feature such an argument is first copied
byte by byte into a 4-aligned frame object, and such a result returned in
d0:d1 is stored there and copied out byte by byte
(`anvil_agg_copy_aligned`).

64-bit atomics call libatomic's `__atomic_*_8` routines on every model, as
GCC does (`cas2.l` would serve only the 68020 to 68040: the 68060 traps it
and ColdFire lacks it), so a program using them links `-latomic`; the
compare-exchange passes the expected value through a frame object, where
the routine leaves the value it found, and `anvil_atomic_is_lock_free`
answers false.

Limitations, each for a stated reason:

- **Position-independent code** is not implemented: the backend states no
  `reloc_model_supported` hook, so `anvil_ctx_set_reloc_model` refuses PIC
  and PIE; the executables are static.
- **Double rounding on the 68881** (68020, 68030): every floating result,
  `fsqrt` and the four operations included, is rounded to extended precision
  and then to its format through the frame's rounding slot, so a result next
  to a rounding midpoint of its format can differ from IEEE's correctly
  rounded one (REVIEW R106 (1): setting the FPCR's rounding precision would
  round once).
- **Floating-point `fsqrt` without an FPU** stays the front end's library
  call; the 68881's transcendental instructions (`fsin`, `fetox`...) are not
  used: the 68040 and 68060 trap them.
- **Members of packed records at odd offsets** on the 68000, 68010 and CPU32:
  an IR access's alignment (`anvil_memory_access_t.alignment`) may not be below
  its type's natural one, so the IR cannot state an under-aligned access, and
  a 16- or 32-bit member of a packed record at an odd offset is accessed as a
  word and faults there (REVIEW R106).
- **`fintrz` on the 68040**, which FPTOSI and FPTOUI use, is not in the
  68040's FPU: Linux's floating-point support package (FPSP) emulates it on
  the unimplemented-instruction trap, so this conversion depends on the
  Linux m68k ABI's environment. GCC instead switches the FPCR to round
  toward zero around `fmove.l`; bare metal without the FPSP needs that form
  (REVIEW R344). A bitcast between an integer and a float goes through the FPU
  (`fmove.s`/`fmove.d`), which quiets a signaling NaN.

Validation: `tests/m68k_codegen_regression.c` checks each model's forms;
the decimal, aggregate-ABI, block memory and FCMP runtime runners
(`tests/run_decimal_runtime.sh`, `run_aggregate_abi.sh`,
`run_mem_runtime.sh`, `run_fcmp_i1_runtime.sh`) execute every model of
`gnu_m68k_models` (`tests/gnu_helpers.sh`) under qemu-user's matching `-cpu`
(`gnu_m68k_model`: CPU32 on `m68020`, the 5475 on `cfv4e`; qemu raises no
address error, so the aligned accesses of the 68000, 68010 and CPU32 are
checked by `mem_ops_regression` and `m68k_codegen_regression`), freestanding, with
`bench/ir/qemu/rt.c` and `softfloat.c` standing in for libgcc on the 68000
and ColdFire (libgcc's m68k multilibs are 68020, 68040 and 68060 code); the
MCC execution suite (`run_exec_tests.sh --arch=m68k --cc=m68k-linux-gnu-gcc`)
and the cobcy corpus link with a Debian m68k sysroot's glibc, a 68020
hard-float build that runs on qemu's 68020, 68030 and 68040 only (the 68060
traps its 64-bit products, ColdFire lacks most of its instructions): code for
the 68060, the 68000 and CPU32 runs there on qemu's 68040 or 68020, and
ColdFire code only in the freestanding runners and `bench/ir`.  Against that
glibc, `math_sqrt_c99` differs on the FPU models: its `sqrtf` returns the
68881's extended result unrounded, which GCC's caller does not round to
float on return; ANVIL's `fssqrt` (or its own rounding) gives the float, as
GCC's inline `fssqrt` and the host do.  Code for the 68000 and CPU32 (and
GCC's reference for them) links `bench/ir/qemu/softfloat.c` ahead of the
sysroot's libgcc, a 68020 build whose floating routines return in fp0; it
passes floating values in general registers, as a soft-float libm would take
them, so the tests that call this hard-float libm (`math_sqrt_c99`,
`library_facts_c11`, the `sqrt` of `unprototyped_calls_c99`) fail there.
`tests/run_qemu.py --corpus --arch=m68k` compiles GCC's reference and MCC's
code for the 68040 (the row's `flags` and `mcc_flags`; `--mcc-flags=-mcpu=`
takes MCC to another model, `--cpu=` both (the reference's name from
`tests/reference_cpu.sh`), linking `softfloat.c` into every program for a
model without an FPU (`gnu_m68k_model`: the 68000, 68010, CPU32, MCF5206
and MCF5208, ColdFire code not running on that glibc), on qemu's default
CPU: at the 68000 the corpus differs as at the 68040 below but for
`condition_flags_c99`, and in the three tests that call libm). With MCC
at the 68040 or the 68060, `condition_flags_c99` differs at -O2 and -O3
under qemu alone: qemu's `fsmove` keeps the extended exponent range, so a
single product below the single range stays nonzero where the hardware
rounds it to -0.0 (GCC's -mcpu=68040 code shows the same under qemu). The
corpus has no reference for the two tests GCC refuses
(`extern_shadow_c99`: an `extern` declaration where a local hides a
`static` one; `constant_overflow_wraps_c99`: a file-scope array bound that
overflows, which GCC takes as variably modified), refuses the 16-aligned
automatic objects of `alignas_c11` and `keyword_spellings_c23`, and differs
in `math_sqrt_c99` as above and where GCC and clang (the reference
elsewhere, whose results MCC follows) disagree: `bitfields_c99` (GCC
promotes `b.y++` of an `unsigned : 5` member to int, clang to unsigned; the
bytes of a union past its first member, which clang's initializer zeroes)
and `generic_conversion_c11` (GCC selects a bit-field by its own width,
`default:`, where clang takes its declared `int`).

### Known limitations (x86 / x86-64)

- **GAS / AT&T output only.** NASM/Intel output is not implemented or exposed
  as a selectable syntax.
- **`u64 -> floating point` is simplified.** `UITOFP` uses the signed
  `cvtsi2ss/cvtsi2sd` path, treating the unsigned source as signed (no full
  unsigned-64 fixup).
- **Aggregates by value in memory are copied when written.** A BYVAL
  argument passed on the stack is read in place unless the callee writes it,
  lets its address go or needs more alignment than its offset gives ("Aggregates
  by value in memory"); then it is copied into the callee's own frame object.
- **Win64 is execution-tested bidirectionally** with a MinGW C shim under Wine:
  C calls Anvil-generated code, Anvil calls a C variadic function, and the gate
  checks stack arguments, shadow space and nonvolatile XMM preservation. Darwin
  remains emit-validated on the Linux host. SysV/Linux x86-64 and ELF x86-32 are
  also execution-tested paths.

### Validation

x86-64 passes the `basic_runtime` execution test and the `mcc` exec suite, and
both backends have MachineIR lowering regression tests
(`tests/x86_64_mir_lowering_regression.c`, `tests/x86_mir_lowering_regression.c`).
x86-32 output is execution-validated by assembling with `as --32` and linking
with `gcc -m32`.

## Debugging Tips

1. **Print IR**: Add debug output to see what IR you're processing
2. **Check Operand Types**: Many bugs come from type mismatches
3. **Verify Offsets**: Stack and memory offsets are common error sources
4. **Test Incrementally**: Start with simple functions, add complexity gradually
5. **Compare with Reference**: Generate code with a known compiler and compare

## Performance Considerations

1. **Minimize Memory Operations**: Keep values in registers when possible
2. **Use Efficient Instructions**: Some operations have faster alternatives
3. **Align Data**: Misaligned access is slow on most architectures
4. **Branch Prediction**: Arrange code to help branch predictors
5. **Instruction Scheduling**: Order instructions to avoid pipeline stalls

## Platform-Specific Code Generation

### OS ABI Support

ANVIL supports multiple OS ABIs through the `anvil_ctx_set_abi()` function. This affects:

- **Symbol naming**: Darwin uses underscore prefix (`_main` vs `main`)
- **Assembly directives**: `.type` (ELF) vs `.p2align` (Mach-O)
- **Section names**: `.text` (ELF) vs `__TEXT,__text` (Mach-O)
- **Relocation syntax**: `:lo12:` (ELF) vs `@PAGE/@PAGEOFF` (Mach-O)

### ARM64 macOS (Apple Silicon) Example

```c
anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
anvil_ctx_set_abi(ctx, ANVIL_ABI_DARWIN);  // Enable macOS mode

// ... build IR ...

// Generated code will have:
// - Underscore prefix on symbols (_main, _printf)
// - Mach-O section directives
// - @PAGE/@PAGEOFF relocations
```

**Linux ARM64:**
```asm
        .globl main
        .type main, @function
main:
        adrp x0, .LC0
        add x0, x0, :lo12:.LC0
        bl printf
        .size main, .-main
```

**macOS ARM64:**
```asm
        .globl _main
        .p2align 2
_main:
        adrp x0, L_.str@PAGE
        add x0, x0, L_.str@PAGEOFF
        bl _printf
```

### Implementing ABI Support in Backends

When implementing a backend that needs ABI-specific code:

```c
static void emit_function(my_backend_t *be, anvil_func_t *func)
{
    bool is_darwin = be->ctx && be->ctx->abi == ANVIL_ABI_DARWIN;
    const char *prefix = is_darwin ? "_" : "";
    
    if (is_darwin) {
        // Mach-O directives
        emit(".globl %s%s\n", prefix, func->name);
        emit(".p2align 2\n");
    } else {
        // ELF directives
        emit(".globl %s\n", func->name);
        emit(".type %s, @function\n", func->name);
    }
    
    emit("%s%s:\n", prefix, func->name);
    // ... emit function body ...
}
```
