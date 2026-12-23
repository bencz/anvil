# ANVIL Documentation Index

## Overview

This documentation provides comprehensive technical details about the ANVIL library for compiler developers, contributors

## Documents

| Document | Description |
|----------|-------------|
| [API.md](API.md) | Complete API reference with all functions, types, and enums |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Internal architecture and design decisions |
| [IR.md](IR.md) | Intermediate Representation specification |
| [OPTIMIZATION.md](OPTIMIZATION.md) | IR optimization passes and pass manager |
| [BACKENDS.md](BACKENDS.md) | Backend system and how to implement new backends |
| [MAINFRAME.md](MAINFRAME.md) | IBM Mainframe backends (S/370, S/390, z/Architecture) |
| [ARM64_REFACTOR.md](ARM64_REFACTOR.md) | ARM64 backend architecture and refactoring notes |
| [HACKING.md](HACKING.md) | Guide for contributors and hackers |
| [OPTIMIZER_IMPLEMENTATION.md](OPTIMIZER_IMPLEMENTATION.md) | Optimizer implementation limits and roadmap (in Portuguese, to be translated) |
| [REVIEW.md](REVIEW.md) | Review findings (correctness, structure, optimizer, SIMD, quality) and their status |
| [WINDOWS_REVIEW.md](WINDOWS_REVIEW.md) | Windows (COFF, Win64) coverage and known defects (in Portuguese, to be translated) |
| [../AGENTS.md](../AGENTS.md) | Rules for agents and contributors working in this repository |

## Quick Reference

### Creating a Simple Function

```c
anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
anvil_module_t *mod = anvil_module_create(ctx, "example");

anvil_type_t *i32 = anvil_type_i32(ctx);
anvil_type_t *params[] = { i32, i32 };
anvil_type_t *func_type = anvil_type_func(ctx, i32, params, 2, false);

anvil_func_t *func = anvil_func_create(mod, "add", func_type, ANVIL_LINK_EXTERNAL);
anvil_block_t *entry = anvil_func_get_entry(func);
anvil_set_insert_point(ctx, entry);

anvil_value_t *a = anvil_func_get_param(func, 0);
anvil_value_t *b = anvil_func_get_param(func, 1);
anvil_value_t *result = anvil_build_add(ctx, a, b, "result");
anvil_build_ret(ctx, result);

char *output = NULL;
size_t len = 0;
anvil_module_codegen(mod, &output, &len);
```

### Supported Architectures

| Architecture | Enum Value | Bits | Endian | Stack | FP Format | ABI |
|--------------|------------|------|--------|-------|-----------|-----|
| x86 | `ANVIL_ARCH_X86` | 32 | Little | Down | IEEE 754 | cdecl / stdcall / fastcall |
| x86-64 | `ANVIL_ARCH_X86_64` | 64 | Little | Down | IEEE 754 | System V / Win64 |
| S/370 | `ANVIL_ARCH_S370` | 24 | Big | Up | HFP | MVS |
| S/370-XA | `ANVIL_ARCH_S370_XA` | 31 | Big | Up | HFP | MVS |
| S/390 | `ANVIL_ARCH_S390` | 31 | Big | Up | HFP | MVS |
| z/Architecture | `ANVIL_ARCH_ZARCH` | 64 | Big | Up | HFP+IEEE | MVS |
| z/Architecture (Linux s390x) | `ANVIL_ARCH_ZARCH` + `ANVIL_ABI_SYSV` | 64 | Big | Down | IEEE 754 | System V (s390x ELF) |
| PowerPC 32 | `ANVIL_ARCH_PPC32` | 32 | Big | Down | IEEE 754 | System V |
| PowerPC 64 | `ANVIL_ARCH_PPC64` | 64 | Big | Down | IEEE 754 | System V |
| PowerPC 64 LE | `ANVIL_ARCH_PPC64LE` | 64 | Little | Down | IEEE 754 | System V |
| ARM64 | `ANVIL_ARCH_ARM64` | 64 | Little | Down | IEEE 754 | System V/Darwin |
| m68k | `ANVIL_ARCH_M68K` | 32 | Big | Down | IEEE 754 | System V (Linux m68k) |

**FP Format Legend:**
- **IEEE 754**: Standard IEEE floating-point
- **HFP**: IBM Hexadecimal Floating Point (base-16 exponent)
- **HFP+IEEE**: Both HFP and IEEE 754 supported

**ABI Legend:**
- **System V**: Standard Unix/Linux ABI (ELF)
- **Win64**: Windows x64 ABI (x86-64) - use `anvil_ctx_set_abi(ctx, ANVIL_ABI_WIN64)`
- **cdecl / stdcall / fastcall**: 32-bit x86 calling conventions
- **Darwin**: macOS/Apple ABI (Mach-O, underscore prefix) - use `anvil_ctx_set_abi(ctx, ANVIL_ABI_DARWIN)`
- **MVS**: IBM z/OS ABI

> **Code generation:** all backends (x86, x86-64, IBM mainframe, PowerPC, and
> ARM64) share the target-independent MachineIR + linear-scan register
> allocator in `src/machine`. The pipeline is: build source IR → verify →
> optimize → backend lower to MachineIR → register allocation → emit assembly.
> See [ARCHITECTURE.md](ARCHITECTURE.md) and [BACKENDS.md](BACKENDS.md).

### Type Quick Reference

| Type | Function | Size |
|------|----------|------|
| void | `anvil_type_void(ctx)` | 0 |
| i8 | `anvil_type_i8(ctx)` | 1 |
| i16 | `anvil_type_i16(ctx)` | 2 |
| i32 | `anvil_type_i32(ctx)` | 4 |
| i64 | `anvil_type_i64(ctx)` | 8 |
| f32 | `anvil_type_f32(ctx)` | 4 |
| f64 | `anvil_type_f64(ctx)` | 8 |
| ptr | `anvil_type_ptr(ctx, pointee)` | arch-dependent |
| decimal | `anvil_type_decimal(ctx, encoding, precision, scale)`, `_unsigned` | packed `(precision + 2) / 2`, zoned `precision` |

### IR Operations Quick Reference

| Category | Operations |
|----------|------------|
| Arithmetic | add, sub, mul, sdiv, udiv, smod, umod, neg |
| Bitwise | and, or, xor, not, shl, shr, sar |
| Compare | cmp_eq, cmp_ne, cmp_lt, cmp_le, cmp_gt, cmp_ge |
| Memory | alloca, load, store, gep, struct_gep |
| Control | br, br_cond, call, ret |
| Convert | trunc, zext, sext, bitcast, ptrtoint, inttoptr |
| Float | fadd, fsub, fmul, fdiv, fneg, fabs, fcmp |
| FP Convert | fptrunc, fpext, fptosi, fptoui, sitofp, uitofp |
| Decimal | `anvil_build_decimal_add`, `_sub`, `_mul`, `_div`, `_move`, `_compare`, `_to_int`, `_from_int` (decimals in storage; IR.md, "Decimal Arithmetic") |

## Recent Features

### CPU Model System
ANVIL now supports CPU model-specific code generation for optimized output:

```c
// Set CPU model for target-specific code generation
anvil_ctx_set_target(ctx, ANVIL_ARCH_PPC64);
anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER9);

// Check available features
if (anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_VSX)) {
    // VSX vector instructions available
}

// Override features manually
anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_VSX);
```

**Supported CPU Models:**
- **PowerPC**: 601, 603, 604, G3 (750), G4 (7400), G4e (7450), 440FP, 476FP, e500mc, e5500, e6500, 970 (G5), POWER4-Power11
- **IBM mainframes**: S/370, S/370-XA, S/390 G1-G6, z900, z990, z9, z10, z196, zEC12, z13-z17 (also `arch5`-`arch15`)
- **ARM64**: Generic, Cortex-A53 to A725 and X1 to X925, Neoverse N1-N3/V1-V3, Apple M1-M4, AmpereOne, Oryon, the levels armv8.1-a to armv9.6-a
- **x86-64**: Generic, x86-64-v2/v3/v4, Core2 to Diamond Rapids and Panther Lake, Zen to Zen 5 (doc/API.md)

**CPU-Specific Optimizations (PPC64):**
- `popcntb`: byte population counts on POWER5 and later and 476FP, `popcntw`/`popcntd` on POWER7+; a generic count before them
- `isel`: Conditional select on POWER7+, branch-based fallback
- `ldbrx/stdbrx`: Byte reversal on POWER7+
- `cmpb`: Byte comparison on POWER6+
- `fcpsgn`: FP copy sign on POWER7+

Example: `examples/cpu_model_test.c`

### Struct Support (STRUCT_GEP)
- Struct field access via `anvil_build_struct_gep()` for all backends
- Automatic field offset calculation at compile time
- Example: `examples/struct_test.c`

### Array Support (GEP)
- Full array indexing via `anvil_build_gep()` for all backends
- Automatic element size calculation and shift optimization
- Example: `examples/array_test.c`

### Floating-Point Support
- Full FP arithmetic for all mainframe backends
- **HFP**: S/370, S/370-XA, S/390 (ADR, MDR, DDR)
- **IEEE 754**: z/Architecture, S/390 optional (ADBR, MDBR, DDBR)
- FP format selection via `anvil_ctx_set_fp_format()`

### Control Flow
- Full loop and conditional support
- Function-prefixed labels (`func$block`) for unique naming
- Direct conditional branches

### Local Variables
- Stack slot allocation via `alloca`
- Direct stack offset addressing
- Automatic dynamic area sizing (includes FP temp areas)

### GCCMVS Compatibility (Mainframes)
- **CSECT**: Blank (no module name prefix)
- **AMODE/RMODE**: `AMODE ANY`, `RMODE ANY` for maximum flexibility
- **Function Names**: UPPERCASE (e.g., `FACTORIAL`, `SUM_ARRAY`)
- **Stack Allocation**: Direct stack offset from R13 (no GETMAIN/FREEMAIN)
- **VL Bit**: NOT cleared, allowing full 31/64-bit addressing
- **Block Labels**: `FUNCNAME$BLOCKNAME` format

### Global Variables Support
- Full support for global variables on all backends
- Direct load/store to globals (no intermediate address calculation)
- Type-aware storage allocation (C, H, F, FD, E, D for mainframes)
- Support for initialized globals with `DC` (Define Constant)
- **Array constant initializers**: `anvil_const_array()` and `anvil_global_set_initializer()`
- UPPERCASE naming convention for mainframes (GCCMVS compatible)
- Example: `examples/global_test.c`

### Mainframe Optimizations
- **AHI/AGHI**: Immediate addition (S/390, z/Architecture)
- **Relative branches**: J/JNZ for better performance
- **Direct stack access**: No intermediate registers for locals
- **Direct global access**: `LARL` and the RX forms; with the general-instructions extension (z10) the relative-long `LRL`/`LGRL`/`STRL`/`STGRL`... for aligned globals
- **Native FP conversion**: CFDBR for IEEE float→int (z/Architecture)
- **Stack-based code**: Faster than GETMAIN/FREEMAIN

### PowerPC Backend Support
- **PPC32**: 32-bit big-endian, System V ABI
- **PPC64 BE**: 64-bit big-endian, ELFv1 ABI with function descriptors
- **PPC64 LE**: 64-bit little-endian, ELFv2 ABI with local entry points
- Full IR operation support (arithmetic, memory, control flow, FP)
- Stack slot allocation for local variables
- String table management for string literals
- Global variable emission

### m68k Backend Support
- 68000/68010, 68020/68030 with a 68881/68882, 68040, 68060, CPU32 and the
  ColdFire 5206, 5208 and 5475; each model's instruction forms follow its
  CPU features (soft float through libgcc on the models without an FPU)
- Linux m68k SysV ABI, GAS Motorola syntax; see
  [BACKENDS.md](BACKENDS.md), "m68k Backend Implementation Notes"

### ARM64 Backend Improvements
**Modular Architecture:**
- `arm64.c`: Main backend (lifecycle, codegen entry points)
- `arm64_internal.h`: Definitions, structures, register constants
- `arm64_helpers.c`: Helper functions (type size/alignment and register names)
- `arm64_mir.c`: Source IR lowering, MachineIR legality checks, regalloc bridge, and assembly emission

**Code Generation:**
- **MachineIR path**: Source IR -> virtual registers -> linear-scan allocation -> spill materialization -> ARM64 assembly
- **PHI node handling**: Edge-copy lowering, including parallel-copy cycles
- **External function calls**: Direct `bl` for symbols and `blr x16` for function pointers
- **Switch lowering**: Compare/branch chains with PHI-aware edge handling
- **Large stack frames**: Uses scratch-register address materialization when ARM64 immediate ranges are exceeded
- **Type-aware memory ops**: `ldr w0`/`str w9` for 32-bit, `ldrb`/`strb` for 8-bit
- **Sign-extending loads**: `ldrsb`, `ldrsh`, `ldrsw` for signed types
- **Parameter lowering**: ABI argument registers copied into allocatable MachineIR virtual registers
- **String pointer arrays**: Proper `.quad .LCn` emission for global arrays of string pointers
- **Variadic function calls (Darwin)**: Variadic args passed on stack as required by AAPCS64 on macOS
- **Array initializers in globals**: Full support for emitting initialized arrays with correct element values
- **Float/double global initializers**: FP constants emitted using bit representation
- **Correct store sizes**: Store instructions use source value type size to avoid corrupting adjacent array elements

### IR Debug/Dump API
New debugging functionality for inspecting IR structures:

```c
#include <anvil/anvil.h>  // anvil_debug.h is included automatically

anvil_print_module(mod);           // Print to stdout
anvil_dump_func(stderr, func);     // Dump to FILE*
char *ir = anvil_module_to_string(mod);  // Get as string (caller frees)
```

Example: `examples/ir_dump_test.c`

### Advanced Examples
Three advanced examples demonstrate generating linkable libraries:

- **`examples/fp_math_lib/`**: FP math library with exportable functions
  - Functions: `fp_add`, `fp_sub`, `fp_mul`, `fp_div`, `fp_neg`, `fp_abs`
  - Build: `make -C examples/fp_math_lib test` (24 tests)

- **`examples/dynamic_array/`**: Dynamic array library calling C functions
  - Demonstrates: `malloc`, `free`, `memcpy` calls from ANVIL code
  - Functions: `array_create`, `array_destroy`, `array_copy`, `array_sum`, `array_max`, `array_min`, `array_count_if`, `array_scale`
  - Build: `make -C examples/dynamic_array test` (41 tests)

- **`examples/base64_lib/`**: Base64 encoding library
  - Demonstrates: bitwise ops, byte manipulation, `select` for conditionals
  - Functions: `base64_encode`, `base64_encoded_len`
  - Build: `make -C examples/base64_lib test` (28 tests)

Or from root: `make test-examples-advanced`
