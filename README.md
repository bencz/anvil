# ANVIL

A C library for compiler code generation: a portable SSA intermediate
representation, a target-independent optimizer, a shared MachineIR layer with
register allocation, and assembly printers for x86, x86-64, ARM64, PowerPC and
the IBM mainframe family.

ANVIL's goal is code as good as clang/LLVM's at `-O2`, through generic IR and
MachineIR optimizations that every target shares. Target policy lives in
descriptors and backend vtables, never in the passes. The
[benchmarks](#benchmarks-anvil-vs-llvm) compare the two kernel by kernel.

## Features

* **Portable source IR**: modules, functions, basic blocks, SSA values, typed
  constants, globals, aggregates, atomics, varargs and structured control flow.
* **Verifier**: `anvil_module_codegen()` rejects invalid IR before
  optimization or backend lowering; the pass manager re-verifies after every
  pass.
* **Optimizer**: SROA, mem2reg, SCCP with known bits, GVN/CSE, strength
  reduction, memory optimizations, CFG simplification, LICM, tail recursion,
  inlining, complete and runtime loop unrolling, loop strength reduction,
  compile-time loop tables, loop and SLP vectorization, and idiom recognizers
  (range tests, byte compares, counter loops). Each idiom is mapped to each
  ISA's best form.
* **MachineIR**: target-independent virtual registers, fixed ABI registers,
  frame and spill slots, copy coalescing, linear-scan allocation with lifetime
  holes and copy hints, rematerialization, spill splitting, shrink-wrapping
  (`anvil_mir_split_early_return`), block layout and constant hoisting.
* **Backends**: x86, x86-64, ARM64, PowerPC 32/64/64LE, S/370, S/370-XA,
  S/390, z/Architecture and m68k (68000 to 68060, CPU32, ColdFire). All lower
  through MachineIR, with ABI descriptors and backend vtables.
* **CPU models**: instruction and SIMD choices follow the selected CPU's
  features, for example SSE2/AVX on x86, LOCGR/TMLL/LLGC on z/Architecture,
  `isel` on PowerPC, and the FPU, 32-bit multiply and divide and `cas` on m68k
  (soft float where a model has no FPU).
* **Assembly output**: GAS for x86, x86-64, ARM64, PowerPC and Linux s390x
  (ELF, Mach-O, COFF) and m68k (ELF, Motorola syntax), HLASM for the
  mainframes.

## Supported Architectures

| Architecture | Bits | Endianness | Stack | FP Format | ABI | Syntax |
|--------------|------|------------|-------|-----------|-----|--------|
| x86 | 32 | Little | Down | IEEE 754 | System V / Darwin / Windows | GAS |
| x86-64 | 64 | Little | Down | IEEE 754 | System V / Darwin / Windows x64 | GAS |
| S/370 | 24 | Big | Up | HFP | MVS arena / MVS OS linkage | Assembler XF (HLASM subset) |
| S/370-XA | 31 | Big | Up | HFP | MVS arena / MVS OS linkage | HLASM |
| S/390 | 31 | Big | Up | HFP | MVS arena / MVS OS linkage | HLASM |
| z/Architecture | 64 | Big | Up | HFP+IEEE | MVS arena / MVS OS linkage (F4SA) | HLASM |
| z/Architecture (Linux s390x) | 64 | Big | Down | IEEE 754 | System V (s390x ELF) | GAS |
| PowerPC 32 | 32 | Big | Down | IEEE 754 | System V | GAS |
| PowerPC 64 | 64 | Big | Down | IEEE 754 | ELFv1 | GAS |
| PowerPC 64 LE | 64 | Little | Down | IEEE 754 | ELFv2 | GAS |
| ARM64 (Linux) | 64 | Little | Down | IEEE 754 | AAPCS64 | GAS |
| ARM64 (macOS) | 64 | Little | Down | IEEE 754 | Darwin | GAS |
| m68k (Linux) | 32 | Big | Down | IEEE 754 | System V (m68k) | GAS (Motorola) |

**Floating-point formats:**
- **IEEE 754**: standard binary floating point.
- **HFP**: IBM hexadecimal floating point (base-16 exponent), used on S/370
  and S/390.
- **HFP+IEEE**: z/Architecture supports both.

**OS ABI variants:**
- **System V**: the standard Unix/Linux ABI (on z/Architecture: the s390x
  ELF ABI, selected with `anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV)`).
- **Darwin**: the macOS ABI (underscore prefix, Mach-O).
- **MVS** (the default): ANVIL's arena linkage, for calls among ANVIL code.
- **MVS OS linkage** (`ANVIL_ABI_MVS_OS`): the standard linkage of MVS and
  z/OS (save areas chained through R13, R1's parameter list), which GCCMVS,
  PDPCLIB, JCC, COBOL and PL/I code call and are called through, and AMODE 64
  Metal C for integer and pointer arguments and results (Metal C returns
  other results through a buffer and keeps its AMODE 31 NAB elsewhere: see
  [doc/MAINFRAME.md](doc/MAINFRAME.md), "The OS linkage of MVS and z/OS");
  XPLINK is not supported.

## Building

```bash
make                         # library and examples
make lib                     # library only
make tests                   # core, optimizer, MachineIR/regalloc, backend and Smalltalk regressions
make test-examples           # generate, assemble, link and run the runtime example
make test-examples-advanced  # fp_math_lib, dynamic_array, base64_lib
make test-aggregate-abi      # aggregate ABI against the C compiler, every target
make bench-ir                # build the IR-level benchmark generator (bench/ir/run.sh runs it)
make sanitize                # the library and MCC under ASan and UBSan (lib/sanitize, samples/mcc/mcc-sanitize)
make test-sanitize           # the regressions under the sanitizers
make test-sanitize-mcc       # the MCC execution corpus compiled by the sanitizer MCC
python3 tests/fuzz_csmith.py run --seeds 1-500  # csmith differential fuzzing (doc/HACKING.md)

make -C samples/mcc          # the MCC C compiler sample
make -C samples/mcc test-all # MCC unit, driver option, syntax, negative, codegen, cross and layout tests
make -C samples/mcc test-exec
make -C samples/smalltalk test
make -C samples/cobcy          # the cobcy COBOL compiler sample and its run-time library
make -C samples/cobcy test     # coblib unit checks and the COBOL execution corpus on the host
make -C samples/cobcy test-cross SYSROOTS=DIR # the corpus on the other targets: i386, Windows x64 (Wine), ARM64, PowerPC, m68k (qemu, DIR/<arch>), mainframes

make clean
sudo make install
```

The suites assume no particular host (they run natively on x86-64, ARM64 and ppc64le Linux): what runs generated code on
the machine builds it for the host's target (MCC's default `-arch` is the host's), and the checks of another target's
text assemble it with that target's assembler or skip with a message (doc/HACKING.md, Testing).

### Native Windows validation

Use Python 3, Clang/LLVM, and the MSVC libraries plus Windows SDK. The validated
toolchain uses Clang's integrated assembler to produce COFF objects and native
PE executables; MASM, NASM, FASM, MinGW and Wine are not needed for this path.

```powershell
py -3 tests/run_windows.py --cc C:/llvm/bin/clang.exe --scope compiler
py -3 tests/run_windows_mcc.py --cc C:/llvm/bin/clang.exe
py -3 tests/run_windows_sanitize.py --cc C:/llvm/bin/clang.exe
py -3 tests/run_windows_abi.py --cc C:/llvm/bin/clang.exe --family aggregate
py -3 tests/run_windows_abi.py --cc C:/llvm/bin/clang.exe --family variadic
py -3 tests/fuzz_windows_optimizer.py --cc C:/llvm/bin/clang.exe --cases 128

# Full audit, including Smalltalk's currently unsupported POSIX services.
# This command returns nonzero while those failures remain.
py -3 tests/run_windows.py --cc C:/llvm/bin/clang.exe --scope all
```

The compiler and logs are kept in `build/windows`. MCC accepts
`-arch=x86_64_windows` (alias `win64`); it uses LLP64 and the Windows calling
conventions. For a generated program using the sample stdio headers:

```powershell
./build/windows/mcc.exe -arch=win64 -std=c99 -Isamples/mcc/includes -o build/windows/hello.s input.c
C:/llvm/bin/clang.exe build/windows/hello.s -Xlinker legacy_stdio_definitions.lib -o build/windows/hello.exe
./build/windows/hello.exe
```

Host services use platform vtables selected by the build (`HOST_PLATFORM=posix`
or `windows` in Makefiles). Target ABI selection is independent of the host.
See [the Windows source review](doc/WINDOWS_REVIEW.md) for tested coverage and
known defects.

## Basic Usage

```c
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>

int main(void)
{
    anvil_error_t error;
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, &error);
    if (!ctx) {
        fprintf(stderr, "anvil: %s\n", anvil_error_string(error));
        return 1;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);   /* O2 */
    anvil_module_t *mod = anvil_module_create(ctx, "my_module");

    /* int add(int a, int b) */
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32, i32 };
    anvil_type_t *func_type = anvil_type_func(ctx, i32, params, 2, false);
    anvil_func_t *func = anvil_func_create(mod, "add", func_type, ANVIL_LINK_EXTERNAL);

    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *a = anvil_func_get_param(func, 0);
    anvil_value_t *b = anvil_func_get_param(func, 1);
    anvil_build_ret(ctx, anvil_build_add(ctx, a, b, "result"));

    /* Verifies, optimizes at the context's level, lowers and prints. */
    char *output = NULL;
    size_t len = 0;
    if (anvil_module_codegen(mod, &output, &len) != ANVIL_OK) {
        fprintf(stderr, "codegen failed: %s\n", anvil_ctx_get_error(ctx));
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
        return 1;
    }
    printf("%s", output);

    free(output);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return 0;
}
```

## Supported IR Operations

* **Arithmetic**: `add`, `sub`, `mul`, `sdiv`/`udiv`, `smod`/`umod`, `neg`;
  `anvil_set_no_wrap` marks exact results.
* **Bitwise**: `and`, `or`, `xor`, `not`, `shl`, `shr` (logical), `sar`
  (arithmetic), `rotl`, `ctpop`, `ctlz`, `cttz` (zero counts its width) and
  `bswap`.
* **Comparison**: `cmp_eq`/`cmp_ne`, `cmp_lt`/`le`/`gt`/`ge` and unsigned
  `_ult`/`_ule`/`_ugt`/`_uge`. An ordered compare's signedness must match its
  operand type. `fcmp` takes a predicate.
* **Memory**: `alloca`, `alloca_dyn`, `load`, `store` (with volatile and
  atomic forms), `gep`, `struct_gep`, globals (`anvil_module_add_global`).
* **Control flow**: `br`, `br_cond`, `switch`, `call` (direct and indirect),
  `ret`/`ret_void`.
* **Conversions**: `trunc`, `zext`, `sext`, `bitcast`, `ptrtoint`/`inttoptr`,
  `fptrunc`, `fpext`, `fptosi`/`fptoui`, `sitofp`/`uitofp`.
* **Floating point**: `fadd`, `fsub`, `fmul`, `fdiv`, `fneg`, `fabs`, and
  `fma` through contraction (`anvil_func_set_fp_contraction`).
* **Decimal**: `anvil_build_decimal_add`/`sub`/`mul`/`div`/`move`/`compare`
  and conversions to and from `i64`, on packed and zoned decimals in storage;
  from `-O1` sums, differences, moves and comparisons of packed fields of 8
  bytes at most become integer arithmetic on their digits (every target but
  SystemZ); the rest are calls of `runtime/anvil_decimal.c`, which the program
  links, or the decimal instructions where the CPU has them and they take the
  operands (SystemZ; POWER8's and POWER9's BCD instructions).
* **Other**: `phi` (with `anvil_phi_add_incoming`), `select`, vectors, atomics
  (8 to 64 bits: compare/exchange, read-modify-write and fences), `va_arg` /
  `va_copy`.

## Supported Types

* Boolean: `i1` (one semantic bit, one-byte storage)
* Integers: `i8`, `i16`, `i32`, `i64` (signed) and `u8`, `u16`, `u32`, `u64`
  (unsigned)
* Floating point: `f32`, `f64`
* Decimal: packed, IBM zoned and ASCII zoned, signed or unsigned, of a
  precision and a scale (`anvil_type_decimal*`)
* Pointers: `anvil_type_ptr(ctx, pointee_type)`
* Arrays: `anvil_type_array(ctx, elem_type, count)`
* Structs and unions: `anvil_type_struct(ctx, name, fields, num_fields)`
* Vectors: integer and floating-point lanes, as the target's cost hook accepts
* Functions: `anvil_type_func(ctx, ret_type, params, num_params, variadic)`;
  `anvil_type_func_cc` and `anvil_type_func_attrs` add a calling convention
  and parameter attributes (`BYVAL`, `SRET`).

### Function pointers

Definitions and declarations keep their `ANVIL_TYPE_FUNC` signature, but the
callable value from `anvil_func_get_value()` is a `ptr<func>`. It can be
stored, loaded and called indirectly, as in C:

```c
anvil_type_t *fn_ptr_type = anvil_type_ptr(ctx, fn_type);
anvil_value_t *slot = anvil_build_alloca(ctx, fn_ptr_type, "slot");
anvil_build_store(ctx, anvil_func_get_value(add_fn), slot);
anvil_value_t *loaded = anvil_build_load(ctx, fn_ptr_type, slot, "loaded_fn");
anvil_value_t *args[] = { anvil_const_i32(ctx, 3), anvil_const_i32(ctx, 4) };
anvil_value_t *result = NULL;
anvil_build_call_checked(ctx, loaded, args, 2, "result", &result);
```

`anvil_build_call_checked()` takes the signature and the effective calling
convention from that type. It returns `true` with a NULL result for a void
call.

## Calling Conventions

| Architecture | Convention | Description |
|--------------|------------|-------------|
| x86 | CDECL (default), STDCALL, FASTCALL | Parameters on the stack, caller cleanup; FASTCALL passes two integers in ECX/EDX |
| x86-64 | System V / Windows x64 | RDI, RSI, RDX, RCX, R8, R9 / RCX, RDX, R8, R9 + shadow space |
| S/370, S/390 | ANVIL MVS arena (default) / MVS OS linkage | R1 points to the parameter list; the OS linkage's is a list of values (`ANVIL_CC_MVS_OS`) or of addresses (`ANVIL_CC_MVS_OS_REF`) |
| z/Architecture | ANVIL arena-64 (default) / MVS OS linkage (F4SA) | R1 points to the parameter list (64-bit) |
| z/Architecture (Linux) | s390x ELF | r2-r6 and f0/f2/f4/f6 for arguments, r2/f0 for the result, 160-byte register save area |
| PPC32 | System V | r3-r10 for arguments, r3 for the result |
| PPC64 BE | ELFv1 | r3-r10, function descriptors |
| PPC64 LE | ELFv2 | r3-r10, local entry points |
| ARM64 (Linux) | AAPCS64 | x0-x7 for arguments, x0 for the result |
| ARM64 (macOS) | Apple ARM64 | x0-x7, variadic arguments on the stack, underscore prefix |
| m68k (Linux) | System V (m68k) | every argument on the stack, d0 (d0:d1) for the result, a0 for pointers, fp0 for floating results with a 68881-family FPU |

An internal, non-variadic function whose every use is a direct call may take a
cheaper convention offered by its backend
(`anvil_backend_ops_t.local_call_convention`). On i386 that is FASTCALL, so a
`static` helper receives its first two integer arguments in registers, as with
clang's internal convention. Targets that already pass arguments in registers
offer none.

## Optimizer

Optimization is target-independent and runs before backend lowering. The pass
manager runs its passes in a fixed order and repeats them to a bounded
fixpoint. The bound defaults to 10 and is set with
`anvil_pass_manager_set_iteration_limit()`. A failing pass, invalid IR or
failure to converge is an error, never a silent success. Every level includes
the one below it:

| Level | Constant | Passes |
|-------|----------|--------|
| O0 | `ANVIL_OPT_NONE` | none (default) |
| Og | `ANVIL_OPT_DEBUG` | copy propagation, store-load propagation |
| O1 | `ANVIL_OPT_BASIC` | Og + mem2reg, constant folding, DCE; codegen preparation; sibling calls |
| O2 | `ANVIL_OPT_STANDARD` | O1 without store-load propagation (load elimination subsumes it) + SROA, SCCP, known bits, GVN, CSE, strength reduction, dead stores, load elimination, CFG simplification, switch tables, LICM with scalar promotion, closed forms of counting loops, tail recursion, inlining (small bodies, single call sites), complete unrolling, loop strength reduction, runtime unrolling, loop tables, loop vectorization |
| O3 | `ANVIL_OPT_AGGRESSIVE` | O2 + twice the inlined body sizes (the caller's growth budget stays), SLP vectorization |

Highlights (details in [doc/OPTIMIZATION.md](doc/OPTIMIZATION.md)):

* **Strength reduction**: power-of-two arithmetic; division by any constant
  through a multiply-high where the target prices it; range tests
  `lo <= x && x <= hi` become one unsigned compare; compares of extended
  narrow values compare the narrow values (a C `char` promoted to `int` is
  compared as a byte).
* **Loop strength reduction**: pointer streams where an index costs a
  multiply or the target's accesses update their base (PowerPC `lbzu`, ARM64
  `[x, #k]!`). Lockstep pointers share one index where `base + index` is free
  (x86, mainframes). Counters run to zero on targets with counter branches
  (PowerPC CTR, SystemZ BRCT), and meeting indexes become a trip counter.
* **Runtime unrolling**: small counted loops get a copy unrolled a number of
  times chosen from the CPU model's loop costs (loop buffer, issue slots a
  taken branch leaves empty), on every target (`anvil_opt_unroll_policy`; doc/OPTIMIZATION.md, "Unroll
  Policy").
* **Loop tables**: a loop computing a constant table, such as CRC32's 256
  entries, runs at compile time into a read-only global.
* **Vectorization**: counted loops (with early exits), open searches (a scan
  for a terminator or delimiter, reading aligned vectors that cannot fault
  past the scalar loop's reads) and SLP groups become vectors only where the
  backend's `vector_operation_cost` hook accepts them for the CPU model.
  Floating-point lanes vectorize by default, with results identical to the
  scalar code; `anvil_func_set_fp_vectorization(func, false)` (MCC:
  `-fno-fp-vectorize`) keeps them scalar. Reductions also need
  `anvil_func_set_fp_reassociation`.
* **Codegen preparation (O1+)**: late loop strength rounds, address sinking,
  loads whose sign no reader observes, local calling conventions, returns
  moved into the blocks of calls in return position, and removal of internal
  functions nothing alive refers to.
* **Sibling calls (O1+)**: a call whose result the function returns becomes
  a jump after the epilogue on x86, ARM64 and PowerPC where the calling
  convention allows it; `anvil_func_set_tail_calls(func, false)` keeps a
  function's frames (MCC does for callers of `setjmp`).

Custom passes, per-pass enabling, statistics and a pass observer are
available through `anvil_opt.h`:

```c
anvil_pass_manager_t *pm = anvil_ctx_get_pass_manager(ctx);
anvil_pass_manager_enable(pm, ANVIL_PASS_CONST_FOLD);
anvil_pass_manager_disable(pm, ANVIL_PASS_DCE);
anvil_module_optimize(mod);
```

## MachineIR and Register Allocation

`include/anvil/anvil_machine.h` exposes the target-independent MachineIR that
every backend lowers to:

- typed virtual registers (GPR/FPR/flags/special), fixed ABI registers, frame,
  spill and dynamic-allocation slots;
- blocks, branches, direct and indirect calls, string literals;
- copy coalescing (including a loop back edge's PHI move into its source),
  local CSE, address-arithmetic folding, constant hoisting, test-block
  duplication, compare sinking, and shrink-wrapping of early returns;
- linear-scan allocation by register class with per-block live segments
  (lifetime holes), chained copy hints, register views of free extensions,
  spill splitting around clobbers, rematerialization and spill-slot reuse;
- a verifier for structural invariants and definite assignment, before and
  after allocation.

The printers share the isel facts (constants, known-zero widths, single
readers, registerless values) and block layout. Each one maps the shared
idioms to its ISA: `test`/`adc`/memory operands on x86, `tbz`/`cinc`/`ldp`/
writeback on ARM64, record forms/`isel`/update forms on PowerPC, and
`TMLL`/`LOCGR`/`BRCT` on SystemZ.

## Benchmarks: ANVIL vs LLVM

Two benchmark sets compare ANVIL with clang/LLVM at `-O2`, on the same
algorithms, and check that both programs print the same output.

* **`bench/ir`** isolates code generation. The kernels are written directly
  against the ANVIL API (`bench/ir/kernels`) and in C for clang
  (`bench/ir/ref`, built with `-fno-builtin`). Both are linked with the same
  driver, and neither is inlined into it. The kernels take the reference
  compiler's relocation model (position independent where it makes PIE by
  default and ANVIL has the form for the target; where it has none, the
  reference is built with `-fno-pie` and both link as static code;
  `tests/run_bench_reloc.sh` checks it). The host's target, and i386 on an
  x86-64 host, run natively and report the best of N runs in milliseconds
  (`--runs`, 10 below) or, with `--insns`, the instructions executed; the
  other targets of ARM64, PowerPC, s390x (the z/Architecture Linux form) and
  m68k run under qemu-user on reduced workloads and report dynamic
  instruction counts (m68k against GCC). `--check` runs each program once and
  compares the outputs, measuring nothing.
  Instruction counts are not time, but they are exact and reproducible.
* **`samples/mcc/tests/bench`** compiles the same C files with MCC (the C
  front end sample on ANVIL) and with clang. It includes front-end effects
  such as C integer promotions and the floating-point policy. Both programs
  take MCC's relocation model (the reference with `-fno-pie` where MCC's
  code is static).
* **`bench/compile`** measures compile time instead: MCC and clang compile
  three fixed csmith programs (`csmith_<seed>.c`, kept as csmith 2.4.0
  generated them) to x86-64 assembly at `-O1` and `-O2`, and the script
  reports the best and the median wall time of each in milliseconds. It needs
  csmith's runtime header (`csmith.h`, Fedora's `csmith-devel`).

Machine: Intel Core i9-11900K, Linux 7.3, Fedora 45, clang 23.1.8, qemu
11.1.4, and for m68k GCC 16.2.1 (`m68k-linux-gnu-gcc`) under the same qemu.
Every table was measured on 2026-12-29 at main fff8ee80, one run after
another on an otherwise idle machine (load average 1.0 to 2.0: the benchmark
itself, and the build's tail at the start; instruction counts do not depend
on it). Ratio = ANVIL / clang (ANVIL / GCC on m68k), so **below 1.00 means
ANVIL is better**.

### Code generation (`bench/ir`, ANVIL API vs clang -O2)

Native targets, best of 10 runs, in milliseconds (± about 5% between runs on
kernels this short):

| kernel | what it stresses | x86-64 clang | x86-64 ANVIL | ratio | i386 clang | i386 ANVIL | ratio |
|--------|------------------|-------------:|-------------:|------:|-----------:|-----------:|------:|
| fib | recursive calls, prologues, argument passing | 20 | 21 | 1.05 | 19 | 20 | 1.05 |
| crc32 | table-driven bit loop, table built by a loop | 98 | 97 | 0.99 | 86 | 97 | 1.13 |
| sieve | byte stores, nested counted loops | 108 | 102 | 0.94 | 109 | 102 | 0.94 |
| matmul | integer multiply-accumulate, strided loads | 19 | 19 | 1.00 | 19 | 19 | 1.00 |
| strings | strlen / strcmp / strcpy / reverse byte loops | 71 | 44 | 0.62 | 74 | 44 | 0.59 |
| qsort | recursion, compares, swaps, branches | 164 | 163 | 0.99 | 160 | 167 | 1.04 |
| lexer | a 74-case switch classifying bytes | 28 | 20 | 0.71 | 27 | 20 | 0.74 |
| hex | hex encoding: signed division of promoted bytes, selects, two stores | 43 | 43 | 1.00 | 51 | 47 | 0.92 |
| bigprime | transform butterflies: 64-bit products modulo a prime | 156 | 159 | 1.02 | 327 | 344 | 1.05 |
| cells | a tape machine's drain loop (computed in closed form) | 5 | 9 | 1.80 | 5 | 7 | 1.40 |
| rare | a counted loop with a call on a cold path back into it | 78 | 71 | 0.91 | 85 | 109 | 1.28 |
| decimal | packed decimal sums and comparisons (both call the run-time routines here) | 106 | 106 | 1.00 | 127 | 129 | 1.02 |

i386 targets `pentium4` (SSE2); clang gets `-march=pentium4` too (`bench/ir/run.sh`).

The same native kernels as user-mode instructions executed (`--insns`, perf;
exact, unaffected by the machine's load), which the milliseconds above do not
always follow:

| kernel | x86-64 clang | x86-64 ANVIL | ratio | i386 clang | i386 ANVIL | ratio |
|--------|--------------:|--------------:|------:|------------:|------------:|------:|
| fib | 328,634,336 | 322,931,457 | 0.98 | 322,940,001 | 283,851,843 | 0.88 |
| crc32 | 414,356,334 | 430,084,883 | 1.04 | 506,443,261 | 427,800,633 | 0.84 |
| sieve | 880,184,598 | 677,458,772 | 0.77 | 910,543,219 | 677,471,256 | 0.74 |
| matmul | 336,854,633 | 319,142,946 | 0.95 | 339,070,018 | 320,962,086 | 0.95 |
| strings | 1,278,602,044 | 953,073,517 | 0.75 | 1,180,385,657 | 953,149,140 | 0.81 |
| qsort | 675,373,777 | 592,998,356 | 0.88 | 612,427,619 | 551,812,390 | 0.90 |
| lexer | 563,252,876 | 458,395,475 | 0.81 | 691,187,763 | 387,101,242 | 0.56 |
| hex | 1,053,840,486 | 969,954,606 | 0.92 | 1,179,678,584 | 1,095,792,625 | 0.93 |
| bigprime | 2,122,158,269 | 2,298,356,533 | 1.08 | 7,086,322,095 | 7,613,784,983 | 1.07 |
| cells | 27,335,470 | 25,711,300 | 0.94 | 25,078,221 | 21,832,024 | 0.87 |
| rare | 1,688,021,332 | 1,686,130,326 | 1.00 | 2,107,251,318 | 2,105,990,762 | 1.00 |
| decimal | 2,577,473,591 | 2,584,027,351 | 1.00 | 2,507,676,048 | 2,511,608,192 | 1.00 |

Under qemu-user, dynamic instructions executed (exact, the same on every run):

| kernel | ARM64 clang | ARM64 ANVIL | ratio | ppc64le clang | ppc64le ANVIL | ratio |
|--------|-------------:|-------------:|------:|---------------:|---------------:|------:|
| fib | 201,459 | 193,099 | 0.96 | 322,936 | 280,749 | 0.87 |
| crc32 | 513,030 | 480,038 | 0.94 | 468,145 | 451,647 | 0.96 |
| sieve | 2,113,850 | 1,620,757 | 0.77 | 2,123,809 | 1,620,784 | 0.76 |
| matmul | 211,988 | 197,348 | 0.93 | 340,798 | 287,790 | 0.84 |
| strings | 253,433 | 196,955 | 0.78 | 292,630 | 242,236 | 0.83 |
| qsort | 797,779 | 815,824 | 1.02 | 1,133,618 | 931,435 | 0.82 |
| lexer | 901,406 | 803,146 | 0.89 | 1,014,229 | 915,953 | 0.90 |
| hex | 1,149,427 | 1,149,435 | 1.00 | 1,183,965 | 1,183,917 | 1.00 |
| bigprime | 707,783 | 770,399 | 1.09 | 896,547 | 951,789 | 1.06 |
| cells | 201,973 | 185,617 | 0.92 | 267,726 | 276,192 | 1.03 |
| rare | 705,306 | 704,322 | 1.00 | 1,115,393 | 983,969 | 0.88 |
| decimal | 2,936,530 | 2,940,642 | 1.00 | 3,534,744 | 407,328 | 0.12 |

| kernel | ppc64 (BE) clang | ppc64 (BE) ANVIL | ratio | ppc32 clang | ppc32 ANVIL | ratio |
|--------|------------------:|------------------:|------:|-------------:|-------------:|------:|
| fib | 316,165 | 294,273 | 0.93 | 294,380 | 241,248 | 0.82 |
| crc32 | 534,066 | 484,466 | 0.91 | 534,613 | 484,891 | 0.91 |
| sieve | 2,014,001 | 1,620,782 | 0.80 | 2,800,578 | 1,620,818 | 0.58 |
| matmul | 388,707 | 355,091 | 0.91 | 390,551 | 355,332 | 0.91 |
| strings | 289,544 | 289,532 | 1.00 | 289,615 | 289,693 | 1.00 |
| qsort | 1,012,847 | 930,038 | 0.92 | 1,049,858 | 793,991 | 0.76 |
| lexer | 991,603 | 811,443 | 0.82 | 926,098 | 745,934 | 0.81 |
| hex | 1,386,273 | 1,312,737 | 0.95 | 1,386,521 | 1,312,989 | 0.95 |
| bigprime | 963,495 | 1,009,960 | 1.05 | 99,959,258 | 104,312,713 | 1.04 |
| cells | 271,077 | 271,377 | 1.00 | 271,308 | 271,604 | 1.00 |
| rare | 1,207,539 | 1,076,131 | 0.89 | 1,338,563 | 1,207,259 | 0.90 |
| decimal | 3,685,955 | 3,694,165 | 1.00 | 3,588,400 | 3,594,558 | 1.00 |

s390x (z/Architecture under the Linux ELF ABI, clang's default CPU the z10,
`bench/ir/run.sh --arch=s390x`), under the same qemu; `decimal` is not run,
since qemu-user executes no packed-decimal instructions:

| kernel | s390x clang | s390x ANVIL | ratio |
|--------|------------:|------------:|------:|
| fib | 212,397 | 175,380 | 0.83 |
| crc32 | 404,979 | 470,026 | 1.16 |
| sieve | 4,305,261 | 1,615,821 | 0.38 |
| matmul | 367,104 | 346,271 | 0.94 |
| strings | 262,484 | 317,534 | 1.21 |
| qsort | 707,240 | 873,171 | 1.23 |
| lexer | 942,364 | 811,304 | 0.86 |
| hex | 1,408,674 | 1,644,122 | 1.17 |
| bigprime | 1,283,762 | 1,700,833 | 1.32 |
| cells | 281,456 | 350,294 | 1.24 |
| rare | 801,946 | 932,018 | 1.16 |
| decimal | not run | not run | not run |

m68k, which clang does not target, against `m68k-linux-gnu-gcc -O2 -mcpu=` the
model (`bench/ir/run.sh --arch=m68k --cpu=`), qemu-user run as that CPU,
dynamic instructions executed (exact, the same on every run):

| kernel | 68020 GCC | 68020 ANVIL | ratio | 68040 GCC | 68040 ANVIL | ratio |
|--------|----------:|------------:|------:|----------:|------------:|------:|
| fib | 186,120 | 221,435 | 1.19 | 186,121 | 221,436 | 1.19 |
| crc32 | 877,390 | 710,603 | 0.81 | 877,391 | 710,604 | 0.81 |
| sieve | 1,634,027 | 1,634,058 | 1.00 | 1,634,028 | 1,634,059 | 1.00 |
| matmul | 484,685 | 989,054 | 2.04 | 484,698 | 733,068 | 1.51 |
| strings | 381,837 | 394,233 | 1.03 | 365,458 | 377,854 | 1.03 |
| qsort | 1,057,535 | 770,092 | 0.73 | 1,057,536 | 770,093 | 0.73 |
| lexer | 1,199,620 | 921,156 | 0.77 | 1,199,621 | 921,157 | 0.77 |
| hex | 1,900,488 | 2,318,496 | 1.22 | 1,900,489 | 2,318,497 | 1.22 |
| bigprime | 107,910,365 | 108,089,186 | 1.00 | 107,781,328 | 108,089,187 | 1.00 |
| cells | 477,943 | 413,539 | 0.87 | 477,944 | 413,540 | 0.87 |
| rare | 1,520,866 | 1,913,626 | 1.26 | 1,520,867 | 1,913,627 | 1.26 |
| decimal | 6,598,903 | 6,607,089 | 1.00 | 6,507,679 | 6,515,865 | 1.00 |

On x86, ARM64 and PowerPC, ANVIL comes out ahead with counter branches and
update-form streams on PowerPC (`lbzu`/`stbu` + `bdnz`; also for indexes like
`2 * i` and `2 * i + 1`, ARM64 `strb [p], #2`), compile-time tables (crc32 on
ARM64, PowerPC and i386), lockstep pointers sharing one index on x86, in-place
index updates, and vectorized open searches (strings on x86, ARM64 and
ppc64le). Switches that only choose values become table lookups on every
target (lexer). ppc64le assumes POWER8, whose BCD instructions add and compare
the packed fields in place of the run-time routine both compilers call
elsewhere (decimal; ppc64 BE and ppc32 assume CPUs without them).

### C compiler sample (`samples/mcc/tests/bench`, MCC -O2 vs clang -O2)

Best of 10 runs, in milliseconds (i386: clang `-m32 -march=pentium4` against
MCC `-arch=x86 -mcpu=pentium4`):

| kernel | x86-64 clang | x86-64 MCC | ratio | i386 clang | i386 MCC | ratio |
|--------|-------------:|-----------:|------:|-----------:|---------:|------:|
| andlut (AND/OR/XOR through a nibble table) | 228 | 299 | 1.31 | 228 | 308 | 1.35 |
| bigprime (number-theoretic transforms, 64-bit products modulo a prime) | 287 | 308 | 1.07 | 349 | 379 | 1.09 |
| calls (small static helpers, structs by value) | 90 | 92 | 1.02 | 61 | 79 | 1.30 |
| countif (conditional counts over an int array) | 13 | 13 | 1.00 | 17 | 13 | 0.76 |
| crc32 | 67 | 67 | 1.00 | 58 | 67 | 1.16 |
| fib | 19 | 21 | 1.11 | 17 | 18 | 1.06 |
| hashmap | 26 | 29 | 1.12 | 26 | 29 | 1.12 |
| hex (signed division of promoted bytes) | 45 | 43 | 0.96 | 44 | 43 | 0.98 |
| lexer (74-case switch) | 27 | 20 | 0.74 | 35 | 20 | 0.57 |
| matflat (double, run-time order, flat int indices) | 13 | 14 | 1.08 | 14 | 14 | 1.00 |
| matmul (double) | 14 | 14 | 1.00 | 14 | 13 | 0.93 |
| nbody (double) | 77 | 88 | 1.14 | 79 | 89 | 1.13 |
| pidigits (a Brainfuck program as C, 30 digits of pi) | 6 | 6 | 1.00 | 5 | 7 | 1.40 |
| qsort | 101 | 131 | 1.30 | 101 | 138 | 1.37 |
| sieve | 84 | 87 | 1.04 | 95 | 92 | 0.97 |
| strings | 18 | 18 | 1.00 | 19 | 18 | 0.95 |

How to reproduce:

```bash
bench/ir/run.sh --arch=x86_64 --runs=10   # also x86 (i386, --cpu=pentium4 by default), arm64, ppc64, ppc64le, ppc32, s390x (--cpu=z10), m68k (against GCC, --cpu=68020)
                                          # without --arch the host's; the host's own architecture runs natively (milliseconds), the others under qemu
bench/ir/run.sh --arch=arm64 --asm=/tmp/asm   # keep both compilers' assembly side by side
bench/ir/run.sh --arch=x86 --insns   # a target run on the host: instructions executed (perf), unaffected by machine load
bench/ir/run.sh --arch=ppc64le --cpu=power9 --intrinsics decimal   # the reference written with the target's intrinsics (ref/intrinsics/)
bench/ir/run.sh --arch=arm64 --cpu=neoverse-v2   # ANVIL, clang (-mcpu) and qemu (-cpu) on one CPU; --qemu-cpu=, --ref-cflags=, --runner= override
samples/mcc/tests/bench/run_bench.sh --runs=10
samples/mcc/tests/bench/run_bench.sh --runs=10 --cc=./cc32 '--mcc-flags=-std=c99 -arch=x86 -mcpu=pentium4'   # cc32: a script running clang -m32 -march=pentium4 "$@"
bench/compile/run.sh --runs=5 --csmith-include=/usr/include   # compile time, MCC and clang -O1/-O2
```

## SystemZ Family Notes

The S/370, S/370-XA, S/390 and z/Architecture implementations live in
`src/backend/systemz/`, with ISA descriptors in `targets/`, linkage policies in
`abi/` and HLASM and GNU assembler printing in `asm/`. Instruction choices
follow the CPU model's facilities: relative branches and immediates, extended
immediates, compare and branch, load and store on condition, IEEE floating
point and 64-bit registers.

These backends have real MIR lowering, allocation and text emission. The
default MVS linkage (the arena) assumes caller-owned arena storage and calls
ANVIL code alone; its 144-byte 64-bit layout is not the IBM F4SA layout.
`ANVIL_ABI_MVS_OS` selects the standard OS linkage instead (the 72-byte save
area at the caller's next available byte, the F4SA on z/Architecture). The
S/370 form prints for Assembler XF and runs under MVS 3.8 (TK5 on Hercules,
`tests/run_tk5.py`): the bench/ir kernels and the MCC corpus assemble there,
OS-linkage code runs with GCCMVS's code and PDPCLIB, and 162 of the 276 MCC
execution programs print what clang's build prints (MCC writes IBM-1047
there). The S/370-XA, S/390
and z/Architecture HLASM output cannot run here, so its correctness rests on
unit tests and review. z/Architecture under `ANVIL_ABI_SYSV` prints the
Linux s390x form (ELF ABI, GNU assembler), which runs under qemu-user: the
kernels of `bench/ir` and the MCC corpus are compared with clang there.
[Implementation notes and IBM manual
references](doc/MAINFRAME.md) document the profiles, ABI discrepancies and
the validation still required.

## Source Organization

Backends are grouped by instruction-set family:

```
src/core/        IR, types, builder, verifier, context, CPU table
src/opt/         target-independent passes and codegen preparation
src/machine/     MachineIR, liveness, coalescing, register allocation, MIR verifier
src/backend/common/  shared lowering helpers, isel facts, block layout, vector ISA tables, GAS data
src/backend/x86/     i386 and x86-64: targets/, abi/, asm/ (GAS printers), lowering and legality
src/backend/arm64/   ARM64 (AAPCS64, Darwin)
src/backend/ppc/     PowerPC 32/64/64LE
src/backend/systemz/ S/370 .. z/Architecture (HLASM; Linux s390x GAS)
src/backend/m68k/    Motorola 68000 family and ColdFire (Linux m68k SysV)
```

Target policy (word size, ABI, address forms, counter branches, unrolling,
local conventions) lives in `anvil_arch_info_t`, the ABI descriptors and
`anvil_backend_ops_t`, never in branches inside lowering or the printers. See
[the backend guide](doc/BACKENDS.md) and
[the architecture overview](doc/ARCHITECTURE.md).

## Adding New Backends

1. Create the backend under `src/backend/<arch>/`, lowering through MachineIR
   so allocation, spills, fixed ABI registers and frame slots stay shared.
2. Implement `anvil_backend_ops_t`:

```c
const anvil_backend_ops_t anvil_backend_myarch = {
    .name = "MyArch",
    .arch = ANVIL_ARCH_MYARCH,
    .init = myarch_init,
    .cleanup = myarch_cleanup,
    .reset = myarch_reset,                    /* clear cached IR pointers */
    .prepare_ir = myarch_prepare_ir,          /* optional IR legalization */
    .codegen_module = myarch_codegen_module,
    .codegen_func = myarch_codegen_func,
    .get_arch_info = myarch_get_arch_info,
    .vector_operation_cost = myarch_cost,     /* optional: what vectorizes */
    .local_call_convention = myarch_local_cc, /* optional */
};
```

3. Add the architecture to `anvil_arch_t` in `anvil.h`, its `anvil_arch_info_t`
   in `src/core/context.c`, and register the backend in `backend.c`.

## Samples

* **MCC** (`samples/mcc`): a C89 to C23 compiler (with GNU extensions) on ANVIL,
  and the integration stress test for the IR, verifier, optimizer and every
  backend. Its 169 execution tests are checked against clang on x86-64
  (all opt levels, haswell with and without FP vectorization), i386 (i486 and
  pentium4) and, under qemu, ARM64, ppc64le, ppc64, ppc32 and s390x, and against
  GCC on m68k (qemu's 68020 and 68040). Generated code
  is checked to be deterministic. See [samples/mcc/README.md](samples/mcc/README.md).
* **Smalltalk** (`samples/smalltalk`): an ahead-of-time Smalltalk built on
  ANVIL: lexer, parser, semantic analysis, a whole-image AOT compiler and a
  native runtime (dispatch, closures, non-local return, exceptions, fibers,
  GC). `make smalltalk-app` builds an application from its manifest and the
  `st-image` sources into a native executable. See
  [samples/smalltalk/README.md](samples/smalltalk/README.md).
* **cobcy** (`samples/cobcy`): a COBOL-85 compiler (hand-written reader for
  fixed and free format with COPY and REPLACE, recursive-descent parser)
  that builds ANVIL IR from the program (one function per program, its
  paragraphs as blocks, PERFORM through a return-point stack; data in COBOL's
  own byte layout, fixed-point arithmetic on int64 and 128-bit decimals) and
  links with coblib, its portable run-time library (editing, MOVE,
  arithmetic, INSPECT/STRING/UNSTRING, intrinsic functions, sequential, line
  sequential files, relative and indexed files as dBASE III tables with
  Clipper NTX indexes, SORT and MERGE, and the SCREEN SECTION on a terminal).
  Its execution corpus runs on x86-64 and i386 and, under qemu, ARM64, ppc32,
  ppc64, ppc64le and m68k; the IBM mainframe targets compile it. See
  [samples/cobcy/README.md](samples/cobcy/README.md).
* **Examples** (`examples/`): a runtime example and three libraries generated
  through the API and linked with C test programs (`fp_math_lib`,
  `dynamic_array`, `base64_lib`).

## IR Debug/Dump API

```c
anvil_print_module(mod);              /* to stdout */
anvil_dump_func(stderr, func);        /* also _module, _block, _instr, _value, _type */
char *text = anvil_module_to_string(mod);
free(text);
```

String constants are escaped in dumps (`\n`, `\t`, `\0`, `\xHH`). MCC writes
the IR before or after optimization with `-dump-ir` / `-dump-ir-opt`, and each
function's MachineIR after register allocation with `-dump-mir`
(`anvil_ctx_set_mir_dump`).

## Roadmap

* Source-level debug information through assembler directives (`.file`/`.loc`
  line tables and DWARF sections written as assembly, as `.cfi` unwinding
  already is)
* RISC-V
* Native z/OS linkage (F4SA, Language Environment) and validation on hardware
* Broader vectorization and idiom recognition

## Documentation

Contributors and agents follow [AGENTS.md](AGENTS.md). See [doc/INDEX.md](doc/INDEX.md) for the documentation map: API
([doc/API.md](doc/API.md)), IR ([doc/IR.md](doc/IR.md)), optimizer
([doc/OPTIMIZATION.md](doc/OPTIMIZATION.md)), backends
([doc/BACKENDS.md](doc/BACKENDS.md)) and the review log
([doc/REVIEW.md](doc/REVIEW.md)). `DOCUMENTATION.md` holds the API reference
with usage examples.

## License

Unlicense
