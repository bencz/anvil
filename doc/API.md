# ANVIL API Reference

Complete API reference for the ANVIL library.

## Table of Contents

1. [Context API](#context-api)
2. [CPU Model API](#cpu-model-api)
3. [Module API](#module-api)
4. [Function API](#function-api)
5. [Block API](#block-api)
6. [Type API](#type-api)
7. [Value API](#value-api)
8. [IR Builder API](#ir-builder-api)
9. [Constants API](#constants-api)
10. [Global Variables API](#global-variables-api)
11. [Optimization API](#optimization-api)
12. [Source-Level Debug Information](#source-level-debug-information)
13. [Debug/Dump API](#debugdump-api)
14. [Enumerations](#enumerations)
15. [Structures](#structures)

## Context API

The context is the root object managing all ANVIL resources.

### anvil_ctx_create / anvil_ctx_create_for_target

```c
anvil_ctx_t *anvil_ctx_create(void);
anvil_ctx_t *anvil_ctx_create_for_target(anvil_arch_t arch, anvil_error_t *error);
```

`anvil_ctx_create()` creates a neutral context with `ANVIL_ARCH_NONE`: it has
no backend, architecture info, `DataLayout`, floating-point format, or builtin
target types. Call `anvil_ctx_set_target()` before creating types, values, or a
module. `anvil_ctx_create_for_target()` performs creation and target selection
atomically and is the preferred constructor when the target is already known.
Use `anvil_ctx_has_target()` when consuming scalar getters such as ABI/CPU whose
sentinel values alone cannot distinguish a neutral context.

**Returns:** Pointer to new context, or NULL on failure. A failed
`anvil_ctx_create_for_target()` leaves no context to read an error from, so it
stores the cause in `*error` when `error` is not NULL (`ANVIL_OK` on success):
`ANVIL_ERR_INVALID_ARG` for an architecture outside `anvil_arch_t`,
`ANVIL_ERR_NOMEM`, or the error `anvil_ctx_set_target()` returned
(`ANVIL_ERR_NO_BACKEND` when no backend is registered for the architecture, or
the backend initialization's error).

**Example:**
```c
anvil_error_t error;
anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, &error);
if (!ctx) {
    fprintf(stderr, "Failed to create context: %s\n", anvil_error_string(error));
    return 1;
}
```

A failed `anvil_ctx_set_target()` leaves a neutral context fully retryable and
exposes no partial layout or builtin types; its error and message stay in the
context (see "Errors").

### Errors

```c
anvil_error_t anvil_ctx_get_last_error(anvil_ctx_t *ctx);
const char *anvil_ctx_get_error(anvil_ctx_t *ctx);
void anvil_ctx_clear_error(anvil_ctx_t *ctx);
const char *anvil_error_string(anvil_error_t error);
```

ANVIL reports failures to its caller: it never aborts, exits or prints. A
function that builds something returns `NULL` (some return `false`), one that
acts returns an `anvil_error_t`. Most failures also record a code and a message
in the context (`anvil_ctx_get_last_error`, `anvil_ctx_get_error`); some
argument checks of the builders and type constructors only return `NULL`. Read
the context right after the failing call: `anvil_ctx_clear_error`, and the
library itself at the start of an operation (`anvil_ctx_set_target`, code
generation, several passes), clear it. A failure deep in code generation
carries its cause in the message ("IR verification failed before optimization:
...").
`anvil_error_string` describes a code ("out of memory", "no backend for the
target architecture"), for a failure that has no context to hold a message:
`anvil_ctx_create_for_target`'s `*error`.

### anvil_ctx_destroy

```c
void anvil_ctx_destroy(anvil_ctx_t *ctx);
```

Destroys a context and frees all associated resources.

**Parameters:**
- `ctx`: Context to destroy

The context owns every module created from it. `anvil_ctx_destroy` destroys any
remaining modules automatically; callers may still destroy individual modules
earlier with `anvil_module_destroy`.

### anvil_ctx_set_target

```c
anvil_error_t anvil_ctx_set_target(anvil_ctx_t *ctx, anvil_arch_t arch);
```

Target selection is mandatory and may occur once. Re-selecting the identical
target is idempotent; changing it is rejected. Before selection,
`anvil_ctx_get_target()` returns `ANVIL_ARCH_NONE`,
`anvil_ctx_get_fp_format()` returns `ANVIL_FP_UNSPECIFIED`, and architecture
info/DataLayout getters return `NULL`. Target-dependent setters return
`ANVIL_ERR_NO_TARGET` after validating their arguments.

Sets the target architecture for code generation.

Each context permits one target selection after creation; use one context per
target. Target-dependent refinements such as ABI may change only before a
module, value, pointer, array, function type, or struct type freezes the
selected `DataLayout`. Every rejected configuration change leaves the prior
backend, architecture and layout unchanged.

**Parameters:**
- `ctx`: Context
- `arch`: Target architecture enum value

**Returns:** `ANVIL_OK` on success, error code on failure.

**Example:**
```c
anvil_ctx_set_target(ctx, ANVIL_ARCH_X86_64);
```

### anvil_ctx_get_target

```c
anvil_arch_t anvil_ctx_get_target(anvil_ctx_t *ctx);
```

Gets the current target architecture.

**Parameters:**
- `ctx`: Context

**Returns:** Current target architecture.

### anvil_ctx_get_data_layout

```c
const anvil_data_layout_t *anvil_ctx_get_data_layout(const anvil_ctx_t *ctx);
```

Returns the immutable target layout, including size, ABI alignment and
preferred alignment for pointers, integer/floating scalars and aggregates.

### anvil_ctx_max_stack_alignment / anvil_ctx_max_global_alignment

```c
size_t anvil_ctx_max_stack_alignment(anvil_ctx_t *ctx);
size_t anvil_ctx_max_global_alignment(anvil_ctx_t *ctx);
```

The largest alignment the target gives an object on the stack (the ABI's
stack alignment, 16 on x86-64, ARM64 and PowerPC; a page,
`ANVIL_MIR_FRAME_ALIGN_MAX`, on i386, m68k and the SystemZ family, whose
prologues realign a frame holding a slot aligned beyond what the callers
keep) and a global one (the object format's: 32768 for Mach-O, 8192 for
COFF; for ELF, which records any power of two, a policy of 65536, Linux
s390x included; 8 for HLASM, whose `DS 0D` aligns data to a doubleword at
most). A front end diagnoses a larger requested alignment;
code generation fails on one rather than misplacing data. Without a
backend hook, both are the largest natural alignment.

### anvil_set_insert_point

```c
bool anvil_set_insert_point(anvil_ctx_t *ctx, anvil_block_t *block);
```

Sets the current insertion point for IR building. Returns `false` with a
context diagnostic when the block is destroyed, foreign, or no longer live.
Passing `NULL` clears the insertion point and succeeds.

**Parameters:**
- `ctx`: Context
- `block`: Block to insert instructions into

**Example:**
```c
anvil_block_t *entry = anvil_func_get_entry(func);
anvil_set_insert_point(ctx, entry);
// Now all anvil_build_* calls will insert into 'entry'
```

### anvil_get_insert_block

```c
anvil_block_t *anvil_get_insert_block(anvil_ctx_t *ctx);
```

Gets the current insertion block.

**Parameters:**
- `ctx`: Context

**Returns:** Current insertion block, or NULL if none set.

### anvil_ctx_set_abi

```c
anvil_error_t anvil_ctx_set_abi(anvil_ctx_t *ctx, anvil_abi_t abi);
```

Sets the OS ABI for platform-specific code generation. Select the ABI before
the assembly syntax: an ABI under which an already selected syntax is not
printed (z/Architecture's Linux form after `ANVIL_SYNTAX_HLASM`) is refused.

**Parameters:**
- `ctx`: Context
- `abi`: ABI variant (`ANVIL_ABI_DEFAULT`, `ANVIL_ABI_SYSV`, `ANVIL_ABI_DARWIN`, `ANVIL_ABI_WIN64`, `ANVIL_ABI_MVS`,
  `ANVIL_ABI_MVS_OS`)

**Returns:** `ANVIL_OK` on success, error code on failure.

**Example:**
```c
// For macOS ARM64 (Apple Silicon)
anvil_ctx_set_target(ctx, ANVIL_ARCH_ARM64);
anvil_ctx_set_abi(ctx, ANVIL_ABI_DARWIN);
```

**Note:** This affects symbol naming (underscore prefix on Darwin), assembly directives, and section names.

**Targets and ABIs:** The `x86` and `x86_64` backends now honor multiple ABIs. For
`x86_64`, SysV, Darwin, and Win64 are all selected through the ABI/calling-convention
descriptor table; for `x86`, the cdecl/stdcall/fastcall conventions are selected the
same way. `anvil_type_func_cc()` stores the immutable effective convention in
the function signature; definitions and direct/indirect CALL sites consume that
same canonical value (SysV/Win64 on x86-64 and cdecl/stdcall/fastcall on x86).

### anvil_ctx_get_abi

```c
anvil_abi_t anvil_ctx_get_abi(anvil_ctx_t *ctx);
```

Gets the current OS ABI.

**Parameters:**
- `ctx`: Context

**Returns:** Current ABI setting.

### anvil_ctx_set_fp_format

```c
anvil_error_t anvil_ctx_set_fp_format(anvil_ctx_t *ctx, anvil_fp_format_t fp_format);
```

Sets the floating-point format for architectures that support multiple formats.

**Parameters:**
- `ctx`: Context
- `fp_format`: FP format (`ANVIL_FP_IEEE754`, `ANVIL_FP_HFP`, `ANVIL_FP_HFP_IEEE`)

**Returns:** `ANVIL_OK` on success, error code on failure.

**Example:**
```c
// Use IEEE 754 on z/Architecture
anvil_ctx_set_target(ctx, ANVIL_ARCH_ZARCH);
anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754);
```

### anvil_ctx_get_fp_format

```c
anvil_fp_format_t anvil_ctx_get_fp_format(anvil_ctx_t *ctx);
```

Gets the current floating-point format.

**Parameters:**
- `ctx`: Context

**Returns:** Current FP format.

### anvil_ctx_set_fp_environment_access

```c
anvil_error_t anvil_ctx_set_fp_environment_access(anvil_ctx_t *ctx, bool accessed);
```

The floating-point environment setting each function created from now on
starts with (`anvil_func_set_fp_environment_access`); not accessed by
default, as in C without `FENV_ACCESS`. A front end whose programs test the
exception flags, change the rounding mode or unmask traps sets it.

**Parameters:**
- `ctx`: Context
- `accessed`: Whether functions may read the floating-point environment

**Returns:** `ANVIL_OK`, or `ANVIL_ERR_INVALID_ARG` without a context.

### anvil_ctx_encode_float

```c
anvil_error_t anvil_ctx_encode_float(anvil_ctx_t *ctx, double value, size_t size, unsigned char *out);
```

Writes `value` as a floating-point number of `size` bytes (4 or 8) in the target's format and byte
order, for a front end that lays out data images itself (initial values of records, tables). Under
`ANVIL_FP_IEEE754` and `ANVIL_FP_HFP_IEEE` it is IEEE 754 binary32 (`value` rounded to it) or binary64;
under `ANVIL_FP_HFP` it is IBM hexadecimal floating point, short (a 24-bit fraction) or long (56 bits),
rounded to nearest from `value` once, ties away from zero: the same encoder gives the HLASM printer
the images of f32 and f64 constants and data.

A magnitude below HFP's smallest (about 5.4e-79) is its true zero, as the hardware gives an underflow
with the exponent-underflow mask off. A value HFP cannot hold (an infinity, a NaN, a magnitude past
about 7.2e75) is the largest magnitude of its sign (a NaN's positive), the one rule code generation
applies to f32 and f64 constants of code and data; `anvil_ctx_float_fits` tells a front end which
values those are, so that it can diagnose them.

**Returns:** `ANVIL_OK`; `ANVIL_ERR_INVALID_ARG` for another size or without a context or buffer;
`ANVIL_ERR_NO_TARGET` before a target is selected.

### anvil_ctx_float_fits

```c
bool anvil_ctx_float_fits(anvil_ctx_t *ctx, double value, size_t size);
```

Whether the target's floating-point format of `size` bytes (4 or 8) holds `value` once rounded to it.
False for a finite value past the format's largest magnitude (1e40 as an IEEE binary32, 1e76 as HFP
short or long) and, under `ANVIL_FP_HFP`, for an infinity or a NaN, which HFP lacks. A value below the
smallest magnitude fits (it is the format's zero or a subnormal). C11 6.4.4p2 requires a diagnostic for
a floating constant out of its type's range: a front end asks this before it makes a constant or lays
out data, as MCC (a warning, as clang and GCC give) and cobcy (for a COMP-1 or COMP-2 VALUE) do; code
generation and `anvil_ctx_encode_float` then give the largest magnitude of the sign.

The answer is the target format's: HFP short holds 1e40, which binary32 does not. An f32 constant
made with `anvil_const_float_rounded` has the whole range of the target's single format.

**Returns:** the answer; false without a context, before a target is selected, or for another size.

### anvil_ctx_round_float

```c
double anvil_ctx_round_float(anvil_ctx_t *ctx, double value, size_t size);
```

`value` rounded once to the target's floating-point format of `size` bytes (4 or 8), the value
`anvil_ctx_encode_float` encodes: binary32 or binary64 under `ANVIL_FP_IEEE754` and
`ANVIL_FP_HFP_IEEE` (a value past binary32's range is an infinity), HFP short or long under
`ANVIL_FP_HFP` (a value HFP cannot hold is its largest magnitude of the sign, a NaN the positive one;
HFP long's largest has 56 significant bits, so it is 2^252 in a double, which encodes back to it). A
front end folding constant expressions in the target's format rounds each operand and result with it,
as MCC does for a static initializer. IEEE 754 before a target is selected; another size returns
`value`.

**Returns:** the rounded value.

## CPU Model API

The CPU model system allows target-specific code generation by specifying the exact processor model. Each CPU model has a set of features (instruction set extensions) that can be queried and used to generate optimized code.

### anvil_ctx_set_cpu

```c
anvil_error_t anvil_ctx_set_cpu(anvil_ctx_t *ctx, anvil_cpu_model_t cpu);
```

Sets the CPU model for target-specific code generation. Features enabled
or disabled earlier (`anvil_ctx_enable_feature`, `anvil_ctx_disable_feature`)
stay applied on top of the new model's set; `anvil_ctx_set_cpu_by_name` with
a model name clears them.

**Parameters:**
- `ctx`: Context
- `cpu`: CPU model enum value

**Returns:** `ANVIL_OK` on success, error code on failure.

**Example:**
```c
// Generate code optimized for IBM POWER9
anvil_ctx_set_target(ctx, ANVIL_ARCH_PPC64);
anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER9);

// Generate code for Apple M1
anvil_ctx_set_target(ctx, ANVIL_ARCH_ARM64);
anvil_ctx_set_cpu(ctx, ANVIL_CPU_ARM64_APPLE_M1);

// Generate code for IBM z15 mainframe
anvil_ctx_set_target(ctx, ANVIL_ARCH_ZARCH);
anvil_ctx_set_cpu(ctx, ANVIL_CPU_ZARCH_Z15);
```

### anvil_ctx_set_cpu_by_name

```c
anvil_error_t anvil_ctx_set_cpu_by_name(anvil_ctx_t *ctx, const char *name);
```

Sets the model and feature changes from one string: `model`,
`model+feature+nofeature...`, or `+feature...` for the current model
(`haswell+avx512vl`, `neoverse-n1+nolse`, `power8+nohtm`). Model and feature
names are those of `anvil_cpu_model_lookup` and `anvil_cpu_feature_lookup`;
the model is the longest part before a `+` that names one, so `power5+` is
the POWER5+ and `power5++altivec` the POWER5+ with AltiVec. A named model starts from its own set (earlier changes are dropped); the
features then apply in order, each as `anvil_ctx_enable_feature` or
`anvil_ctx_disable_feature`. An unknown part changes nothing and returns
`ANVIL_ERR_INVALID_ARG` with the part named in the context's error. MCC's
`-mcpu=`, cobcy's `-mcpu=` and `anvil-bench-gen --cpu=` take this form.

### anvil_ctx_get_cpu

```c
anvil_cpu_model_t anvil_ctx_get_cpu(anvil_ctx_t *ctx);
```

Gets the current CPU model.

**Parameters:**
- `ctx`: Context

**Returns:** Current CPU model.

### anvil_ctx_get_cpu_features

```c
anvil_cpu_features_t anvil_ctx_get_cpu_features(anvil_ctx_t *ctx);
```

Gets the CPU features for the current CPU model (including any manual overrides), less those the
architecture's mode lacks (`anvil_cpu_arch_feature_mask`).

**Parameters:**
- `ctx`: Context

**Returns:** Bitfield of active CPU features.

### anvil_ctx_has_feature

```c
bool anvil_ctx_has_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature);
```

Checks if a specific feature is available for the current CPU model.

**Parameters:**
- `ctx`: Context
- `feature`: Feature flag to check

**Returns:** `true` if feature is available, `false` otherwise.

**Example:**
```c
anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER8);

if (anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_VSX)) {
    // Can use VSX vector instructions
}

if (anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_HTM)) {
    // Can use Hardware Transactional Memory
}
```

### anvil_ctx_enable_feature

```c
anvil_error_t anvil_ctx_enable_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature);
```

Manually enables a specific feature (overrides CPU model defaults). The
feature comes with every feature it builds on (enabling AVX-512 VL enables
AVX-512 F, AVX2, AVX, FMA, F16C and the SSE levels; see "Feature
dependencies" below), and none of them stays disabled. Any bit the
architecture has is accepted (`anvil_cpu_arch_feature_mask`), whether or
not a model carries it. Another family's bit, and a bit of the family that
this architecture lacks (a 64-bit-only x86 feature on i386), is refused
with `ANVIL_ERR_INVALID_ARG`.

**Parameters:**
- `ctx`: Context
- `feature`: Feature flag to enable

**Returns:** `ANVIL_OK` on success; `ANVIL_ERR_INVALID_ARG` for a bit the
family does not define; `ANVIL_ERR_NO_TARGET` before a target is selected.

**Example:**
```c
// Force enable HTM even if CPU model doesn't have it
anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_PPC_HTM);
```

### anvil_ctx_disable_feature

```c
anvil_error_t anvil_ctx_disable_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature);
```

Manually disables a specific feature (overrides CPU model defaults).
Every feature that builds on it goes too, whether the model or an
enabled feature brought it: disabling AVX removes AVX2, FMA, F16C, VAES,
VPCLMULQDQ, AVX-VNNI and AVX-512, and keeps SSE4.2, AES, PCLMUL and the
scalar extensions. A later `anvil_ctx_enable_feature` of one of them
enables it again with what it needs. A target mode's own feature
(`ANVIL_FEATURE_PPC_64BIT_MODE` on 64-bit PowerPC, big and little endian;
`ANVIL_FEATURE_ZARCH_64BIT` on z/Architecture) and the features it needs
are never disabled in that mode: the call, or an `anvil_ctx_set_cpu_by_name`
part such as `no64bit`, returns `ANVIL_ERR_INVALID_ARG` and changes nothing.

**Parameters:**
- `ctx`: Context
- `feature`: Feature flag to disable

**Returns:** `ANVIL_OK` on success.

**Example:**
```c
// Disable VSX to generate more compatible code
anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_VSX);
```

### anvil_ctx_set_vector_width_limit

```c
anvil_error_t anvil_ctx_set_vector_width_limit(anvil_ctx_t *ctx, size_t bytes);
size_t anvil_ctx_get_vector_width_limit(anvil_ctx_t *ctx);
```

Sets the widest vectors the loop vectorizer and SLP form, in bytes (a C
compiler's `-mprefer-vector-width`; MCC's `-mprefer-vector-width=BITS`): it
replaces the target's tuning, up to the widest vector the CPU runs (Skylake-AVX512
prefers 32 bytes; a limit of 64 gives 64 once 512-bit rows exist, a limit of 16
gives 16). `0`, the default, leaves the width to the target's tuning. Vector
types a front end builds itself are not limited.

**Parameters:**
- `ctx`: Context
- `bytes`: `0` or a power of two

**Returns:** `ANVIL_OK`, or `ANVIL_ERR_INVALID_ARG` for another value (the
limit then stays as it was) or a `NULL` context.

### anvil_ctx_set_scheduling

```c
anvil_error_t anvil_ctx_set_scheduling(anvil_ctx_t *ctx, anvil_schedule_mode_t mode);
anvil_schedule_mode_t anvil_ctx_get_scheduling(anvil_ctx_t *ctx);
```

Whether code generation reorders each block's instructions by the CPU
model's scheduling model (`anvil_cpu_sched_model`, doc/BACKENDS.md "Scheduling
models"). `ANVIL_SCHEDULE_DEFAULT`: for a model that issues in order, from
`ANVIL_OPT_STANDARD` on; `ANVIL_SCHEDULE_ALWAYS`: for every model that has a
scheduling model, at every level (MCC `-fschedule-insns`);
`ANVIL_SCHEDULE_OFF`: never (`-fno-schedule-insns`). The generic models and
the architecture levels have no scheduling model. The mode governs both
passes, the one before register allocation and the one after it; the pass
after allocation never runs for a model that issues out of order, even with
`ANVIL_SCHEDULE_ALWAYS`.

**Returns:** `ANVIL_OK`, or `ANVIL_ERR_INVALID_ARG` for another mode (the
mode then stays as it was) or a `NULL` context.

### anvil_vector_preferred_bytes

```c
size_t anvil_vector_preferred_bytes(anvil_ctx_t *ctx, anvil_type_t *element);
```

The widest vector, in bytes, the vectorizers form of `element` lanes on the
configured CPU: the backend's `preferred_vector_bytes` (a tuning choice, which
may be narrower than the widest vector the CPU runs), or the context's limit
where one is set, up to the backend's `widest_vector_bytes`. The vectorizers
price each power-of-two width from two lanes up to it with
`anvil_vector_operation_cost` and take the cheapest. x86 answers 32 with AVX2
(FP lanes with AVX alone), narrowed by the CPU model's tuning (16 on
Bulldozer, Piledriver and Zen 1, which split 256-bit operations), 16 with SSE2;
ARM64 with NEON and PowerPC with VSX answer 16 (their vector registers are 128
bits); 0 elsewhere (i386 before SSE2, earlier PowerPC, the SystemZ family).

**Returns:** the width, or `0` when the vectorizers form no vectors of the
type (no target, or an element no vector's lanes may have: `NULL`, `i1`, a
pointer, a vector or an aggregate).

### anvil_cpu_model_name

```c
const char *anvil_cpu_model_name(anvil_cpu_model_t cpu);
```

Gets the name of a CPU model as a string.

**Parameters:**
- `cpu`: CPU model enum value

**Returns:** CPU model name string.

### anvil_cpu_model_lookup

```c
bool anvil_cpu_model_lookup(anvil_arch_t arch, const char *name, anvil_cpu_model_t *cpu);
```

Finds a model by its name (as `anvil_cpu_model_name` spells it) or by one
of its aliases (other compilers' spellings: `icelake`, `znver1`-`znver5`;
`armv8-a`; `750`, `7400`, `7450`, `603e`, `604e`; `zEC12`, `arch5`-`arch15`)
among the models that run code for `arch`. Returns `false` when none
matches.

### anvil_cpu_feature_lookup / anvil_cpu_feature_name / anvil_cpu_arch_feature_mask

```c
bool anvil_cpu_feature_lookup(anvil_arch_t arch, const char *name, anvil_cpu_features_t *feature);
const char *anvil_cpu_feature_name(anvil_arch_t arch, anvil_cpu_features_t feature);
anvil_cpu_features_t anvil_cpu_arch_feature_mask(anvil_arch_t arch);
```

A feature `arch` has by its name, a feature's name, and every bit `arch`
has: its family's, less those some modes of the family lack. CMPXCHG16B,
APX and CMPccXADD exist in 64-bit mode only, so i386 has none of them
(`cx16` is refused there, though clang and GCC take `-mcx16` with `-m32`),
and an x86-64 model selected for i386 drops them; likewise a 64-bit
PowerPC model selected for 32-bit PowerPC drops `ANVIL_FEATURE_PPC_64BIT_MODE`
and a z/Architecture model selected for S/390 drops
`ANVIL_FEATURE_ZARCH_64BIT`, that code keeping 32-bit registers. Names follow clang and
GCC where they have one (the `-m<feature>` and target-feature spellings):
`avx512vl`, `sse4.1`, `power8-vector`, `vector-enhancements-1`, `sve2`.
The tables below list them.
S/370 and S/370-XA take none (the mainframe facilities begin with
ESA/390), so their mask is 0.

### anvil_arch_default_cpu

```c
anvil_cpu_model_t anvil_arch_default_cpu(anvil_arch_t arch);
```

Gets the default CPU model for an architecture: `x86-64` for x86-64,
`pentium4` for i386 (SSE2 floating point, the model clang `-m32` targets;
every i386 model without SSE2 selects the x87 unit), `generic` for ARM64,
`g3` for ppc32, `power4` for ppc64, `power8` for ppc64le, `s370` for S/370,
`s370-xa` for S/370-XA, `g5` for S/390 and `z900` for z/Architecture. A context starts on the
model its ABI's platform assumes, which is this one except where the
backend's `default_cpu` hook names another (Darwin ARM64: `apple-m1`, the
first Apple Silicon core). Changing the ABI moves a context still on the
old ABI's default to the new one's; a model the client chose stays.
`anvil_ctx_set_cpu(ctx, ANVIL_CPU_GENERIC)` selects the platform's default.

**Parameters:**
- `arch`: Architecture enum value

**Returns:** Default CPU model for the architecture.

### anvil_cpu_model_features

```c
anvil_cpu_features_t anvil_cpu_model_features(anvil_cpu_model_t cpu);
```

Gets the features for a specific CPU model (without context overrides).

**Parameters:**
- `cpu`: CPU model enum value

**Returns:** Bitfield of CPU features.

### anvil_cpu_sched_model

```c
const anvil_sched_model_t *anvil_cpu_sched_model(anvil_cpu_model_t cpu);
anvil_sched_unit_t anvil_sched_class_unit(anvil_sched_class_t sched_class);
```

The scheduling model of a CPU model (issue width, in-order issue, units per
kind, a latency and a busy time per instruction class), NULL for the generic
models, the architecture levels and an unknown model; and the unit kind an
instruction class runs on.

### Supported CPU Models

#### PowerPC

Feature sets follow clang 23 (`-mcpu=X -E -dM`), GCC's `rs6000-cpus.def`
and LLVM's `PPC.td`; e6500 and 476FP are GCC's only. LLVM gives the 440
`isel`, which the 440 core lacks (GCC does not). 32-bit models run on
ppc32 only; 64-bit models on every PowerPC architecture.

| Name | Enum | Features |
|---|---|---|
| `601` | `ANVIL_CPU_PPC_601` | none (no time base, no graphics group) |
| `603` (`603e`), `604` (`604e`), `g3` (`750`) | `_PPC_603`, `_PPC_604`, `_PPC_G3` | GFXOPT, MFTB |
| `g4` (`7400`), `g4e` (`7450`) | `_PPC_G4` (7400/7410), `_PPC_G4E` (7450/7455/7447/7448) | + ALTIVEC |
| `440fp` | `ANVIL_CPU_PPC_440FP` | MFTB (no fsqrt, no isel) |
| `476fp` | `ANVIL_CPU_PPC_476FP` | GFXOPT, MFTB, MFOCRF, FPRND, CMPB, POPCNTB |
| `e500mc` | `ANVIL_CPU_PPC_E500MC` | GFXOPT, MFTB, ISEL |
| `e5500` | `ANVIL_CPU_PPC64_E5500` | 64BIT, GFXOPT, MFTB, ISEL, MFOCRF |
| `e6500` | `ANVIL_CPU_PPC64_E6500` | e5500 + ALTIVEC |
| `power4`, `power4+` | `_PPC64_POWER4`, `_PPC64_POWER4P` | 64BIT, FSQRT, GFXOPT, MFTB, MFOCRF |
| `power5` | `ANVIL_CPU_PPC64_POWER5` | power4 + POPCNTB |
| `970`, `970fx`, `970mp` | `_PPC64_970` ... | power4 + ALTIVEC |
| `power5+` | `ANVIL_CPU_PPC64_POWER5P` | power5 + FPRND |
| `power6` | `ANVIL_CPU_PPC64_POWER6` | power5+ + ALTIVEC, CMPB, DFP, FCPSGN, LFIWAX |
| `power7` | `ANVIL_CPU_PPC64_POWER7` | power6 + VSX, FPCVT, POPCNTD, ISEL, LDBRX |
| `power8` | `ANVIL_CPU_PPC64_POWER8` | power7 + POWER8_VEC, DIRECT_MOVE, PARTWORD_ATOMICS, HTM, ISA207 |
| `power9` | `ANVIL_CPU_PPC64_POWER9` | power8 + POWER9_VEC, ISA300 |
| `power10`, `power11` | `_PPC64_POWER10`, `_PPC64_POWER11` | power9 without HTM + POWER10_VEC, PREFIXED, PCREL, MMA, ISA310 |

#### IBM Mainframe

`s370`, `s370-xa`, the ESA/390 `g1`-`g6`, and the z/Architecture models
`z900`, `z990`, `z9`, `z10`, `z196`, `zec12` (also `zEC12`), `z13`, `z14`,
`z15`, `z16`, `z17` (`ANVIL_CPU_ZARCH_Z900` ... `ANVIL_CPU_ZARCH_Z17`), also
named by GCC's levels `arch5` (z900) to `arch15` (z17). Their facilities are
listed in doc/MAINFRAME.md. A z/Architecture model runs the S/390 target in
AMODE 31.

#### ARM64

Feature sets follow clang 23 (`clang --target=aarch64-linux-gnu -mcpu=X
--print-enabled-extensions`; `-march=X` for the architecture levels),
restricted to the bits ANVIL defines. Darwin starts at `apple-m1`.

| Name | Enum | Features |
|---|---|---|
| `generic`, `armv8-a` | `ANVIL_CPU_ARM64_GENERIC` | SIMD (Armv8.0-A) |
| `cortex-a53`, `cortex-a57`, `cortex-a72`, `cortex-a73` | `_CORTEX_A53` ... | SIMD, CRC, AES, SHA1, SHA2 |
| `cortex-a55`, `cortex-a75`, `cortex-a76`, `cortex-a77`, `cortex-a78`, `cortex-x1`, `neoverse-n1` | `_CORTEX_A55` ... `_NEOVERSE_N1` | the above + LSE, RCPC, FP16, DOTPROD, RDM (Armv8.2-A cores) |
| `neoverse-v1` | `ANVIL_CPU_ARM64_NEOVERSE_V1` | neoverse-n1 + LSE2, RCPC2, FLAGM, JSCVT, FCMA, PAUTH, FHM, SHA3, SM4, BF16, I8MM, SVE |
| `cortex-a510`, `-a520`, `-a710`, `-a715`, `-a720`, `-a725`, `cortex-x2`, `-x3`, `-x4`, `-x925`, `neoverse-n2`, `-n3`, `-v2` | `_CORTEX_A510` ... `_NEOVERSE_V2` | the Armv9.0 core set: LSE, LSE2, RCPC, RCPC2, CRC, DOTPROD, I8MM, BF16, FP16, FHM, SVE, SVE2, SVE2-BitPerm, FLAGM, JSCVT, FCMA, FRINTTS, PAUTH, BTI, RDM (cryptography is optional on these cores; LLVM leaves it off) |
| `neoverse-v3` | `ANVIL_CPU_ARM64_NEOVERSE_V3` | the Armv9.0 core set + LS64 |
| `apple-m1` | `ANVIL_CPU_ARM64_APPLE_M1` | neoverse-n1 + LSE2, RCPC2, FLAGM, JSCVT, FCMA, PAUTH, FRINTTS, FHM, SHA3 |
| `apple-m2`, `apple-m3`, `ampere1` | `_APPLE_M2`, `_APPLE_M3`, `_AMPERE1` | apple-m1 + I8MM, BF16, BTI |
| `apple-m4` | `ANVIL_CPU_ARM64_APPLE_M4` | apple-m3 + SME, SME2 (no SVE) |
| `ampere1a`, `oryon-1` | `_AMPERE1A`, `_ORYON1` | ampere1 + SM4 |
| `ampere1b` | `ANVIL_CPU_ARM64_AMPERE1B` | ampere1a + CSSC |
| `armv8.1-a`, `armv8.2-a` | `_V8_1A`, `_V8_2A` | SIMD, CRC, LSE, RDM (no cryptography in any level) |
| `armv8.3-a` | `ANVIL_CPU_ARM64_V8_3A` | + RCPC, JSCVT, FCMA, PAUTH |
| `armv8.4-a` | `ANVIL_CPU_ARM64_V8_4A` | + DOTPROD, LSE2, RCPC2, FLAGM |
| `armv8.5-a` | `ANVIL_CPU_ARM64_V8_5A` | + FRINTTS, BTI |
| `armv8.6-a`, `armv8.7-a` | `_V8_6A`, `_V8_7A` | + BF16, I8MM |
| `armv8.8-a` | `ANVIL_CPU_ARM64_V8_8A` | + MOPS |
| `armv8.9-a` | `ANVIL_CPU_ARM64_V8_9A` | + CSSC |
| `armv9-a` | `ANVIL_CPU_ARM64_V9A` | armv8.5-a + FP16, SVE, SVE2 |
| `armv9.1-a`, `armv9.2-a` | `_V9_1A`, `_V9_2A` | + BF16, I8MM |
| `armv9.3-a` | `ANVIL_CPU_ARM64_V9_3A` | + MOPS |
| `armv9.4-a` | `ANVIL_CPU_ARM64_V9_4A` | + SVE2.1, CSSC |
| `armv9.5-a`, `armv9.6-a` | `_V9_5A`, `_V9_6A` | + CPA |

#### x86 and x86-64

The x86-64 models also run i386 code. Feature sets follow clang 23 and
GCC 16 (`clang -march=X -E -dM -x c /dev/null`), restricted to the bits
ANVIL defines; every model also has i486, CX8, CMOV, MMX, SSE and SSE2.

| Name | Enum | Features (beyond the row it builds on) |
|---|---|---|
| `x86-64` | `ANVIL_CPU_X86_64_GENERIC` | SSE2 |
| `nocona` | `ANVIL_CPU_X86_64_NOCONA` | SSE3, CX16 |
| `core2` | `ANVIL_CPU_X86_64_CORE2` | nocona + SSSE3 |
| `x86-64-v2`, `nehalem` | `ANVIL_CPU_X86_64_V2`, `_NEHALEM` | core2 + SSE4.1, SSE4.2, POPCNT |
| `westmere` | `ANVIL_CPU_X86_64_WESTMERE` | v2 + PCLMUL |
| `sandybridge` | `ANVIL_CPU_X86_64_SANDYBRIDGE` | westmere + AVX |
| `ivybridge` | `ANVIL_CPU_X86_64_IVYBRIDGE` | sandybridge + F16C |
| `x86-64-v3` | `ANVIL_CPU_X86_64_V3` | v2 + AVX, AVX2, FMA, F16C, BMI1, BMI2, LZCNT, MOVBE |
| `haswell` | `ANVIL_CPU_X86_64_HASWELL` | v3 + PCLMUL (no AES: clang and GCC leave it to Skylake) |
| `broadwell` | `ANVIL_CPU_X86_64_BROADWELL` | haswell + ADX |
| `skylake` | `ANVIL_CPU_X86_64_SKYLAKE` | broadwell + AES |
| `alderlake`, `raptorlake`, `meteorlake` | `_ALDERLAKE`, `_RAPTORLAKE`, `_METEORLAKE` | skylake + SHA, VAES, VPCLMULQDQ, GFNI, AVX-VNNI |
| `arrowlake`, `arrowlake-s`, `lunarlake`, `pantherlake`, `sierraforest`, `clearwaterforest` | `_ARROWLAKE`, `_ARROWLAKE_S`, `_LUNARLAKE`, `_PANTHERLAKE`, `_SIERRAFOREST`, `_CLEARWATERFOREST` | alderlake + AVX-IFMA, AVX-VNNI-INT8, CMPCCXADD |
| `x86-64-v4` | `ANVIL_CPU_X86_64_V4` | v3 + AVX-512 F, CD, BW, DQ, VL |
| `skylake-avx512` | `ANVIL_CPU_X86_64_SKYLAKE_AVX512` | skylake + AVX-512 F, CD, BW, DQ, VL |
| `cascadelake` | `ANVIL_CPU_X86_64_CASCADELAKE` | skylake-avx512 + AVX-512 VNNI |
| `cooperlake` | `ANVIL_CPU_X86_64_COOPERLAKE` | cascadelake + AVX-512 BF16 |
| `icelake-client` (alias `icelake`), `icelake-server`, `tigerlake`, `rocketlake` | `_ICELAKE`, `_ICELAKE_SERVER`, `_TIGERLAKE`, `_ROCKETLAKE` | cascadelake + AVX-512 VBMI, VBMI2, BITALG, VPOPCNTDQ, IFMA, SHA, VAES, VPCLMULQDQ, GFNI |
| `sapphirerapids`, `emeraldrapids` | `_SAPPHIRERAPIDS`, `_EMERALDRAPIDS` | icelake + AVX-512 BF16, FP16, AVX-VNNI |
| `graniterapids` | `ANVIL_CPU_X86_64_GRANITERAPIDS` | sapphirerapids + AVX10.1 (as GCC and Intel list it; clang 23 does not set the bit) |
| `diamondrapids` | `ANVIL_CPU_X86_64_DIAMONDRAPIDS` | graniterapids + AVX10.2, AVX-IFMA, AVX-VNNI-INT8, CMPCCXADD, APX |
| `k8` | `ANVIL_CPU_X86_64_K8` | SSE2 (the first K8 revisions) |
| `k8-sse3` | `ANVIL_CPU_X86_64_K8_SSE3` | k8 + SSE3, CX16 (revision E and later) |
| `k10` (alias `amdfam10`) | `ANVIL_CPU_X86_64_K10` | k8-sse3 + SSE4a, POPCNT, LZCNT (family 10h: no SSSE3 or SSE4.1/4.2) |
| `bulldozer` (`bdver1`) | `ANVIL_CPU_X86_64_BULLDOZER` | k10 + SSSE3, SSE4.1, SSE4.2, AVX, AES, PCLMUL (FMA4 only: no FMA3; no MOVBE) |
| `piledriver` (`bdver2`) | `ANVIL_CPU_X86_64_PILEDRIVER` | bulldozer + FMA, BMI1, F16C (no MOVBE or BMI2) |
| `zen` (alias `znver1`), `zen2` (`znver2`) | `_ZEN`, `_ZEN2` | skylake + SHA, SSE4a |
| `zen3` (`znver3`) | `ANVIL_CPU_X86_64_ZEN3` | zen + VAES, VPCLMULQDQ |
| `zen4` (`znver4`) | `ANVIL_CPU_X86_64_ZEN4` | zen3 + GFNI, AVX-512 F, CD, BW, DQ, VL, VNNI, BF16, VBMI, VBMI2, BITALG, VPOPCNTDQ, IFMA (no FP16) |
| `zen5` (`znver5`) | `ANVIL_CPU_X86_64_ZEN5` | zen4 + AVX-VNNI |

The i386 models are `i386`, `i486`, `pentium`, `pentium-mmx`, `pentium-pro`,
`pentium2`, `pentium3`, `pentium4` (the default), `k6`, `athlon` (the K7 before the
Athlon XP: CX8, MMX, CMOV, no SSE) and `athlon-xp` (`athlon` + SSE).

#### m68k
- `ANVIL_CPU_M68K_68000`, `ANVIL_CPU_M68K_68010` - MC68000, MC68010 (no FPU)
- `ANVIL_CPU_M68K_68020`, `ANVIL_CPU_M68K_68030` - MC68020, MC68030 with a 68881/68882 FPU (the default: 68020)
- `ANVIL_CPU_M68K_68040`, `ANVIL_CPU_M68K_68060` - MC68040, MC68060 (integrated FPU)
- `ANVIL_CPU_M68K_CPU32` - CPU32 (68332 family, no FPU)
- `ANVIL_CPU_M68K_5206`, `ANVIL_CPU_M68K_5208` - ColdFire MCF5206 (ISA_A), MCF5208 (ISA_A+, divide unit)
- `ANVIL_CPU_M68K_5475` - ColdFire MCF5475 (V4e: ISA_B, divide unit, FPU)

### CPU Feature Flags

#### PowerPC Features

| Feature | Name | Needs | Read by |
|---|---|---|---|
| `ANVIL_FEATURE_PPC_64BIT` | `64bit` | | `fcfid`/`fctidz` (`ppc_emit.c`) |
| `ANVIL_FEATURE_PPC_64BIT_MODE` | `64bit-mode` | 64bit | 64-bit modes only: doubleword general registers, so GPR splats and reductions (`mtvsrd`/`mfvsrd`), `mulhd`/`mulhdu`, `rotld`, 64-bit `sradi` absolute values (`ppc_vector.c`) |
| `ANVIL_FEATURE_PPC_FPCVT` | `fpcvt` | | `fcfids`/`fcfidu`/`fctiwuz`/`fctiduz` |
| `ANVIL_FEATURE_PPC_FSQRT` | `fsqrt` | | `fsqrt(s)` (`ppc_vector.c`) |
| `ANVIL_FEATURE_PPC_ISEL` | `isel` | | `isel` selects (a 0 arm needs no register) |
| `ANVIL_FEATURE_PPC_ISA207` | `isa-v207-instructions` | | little-endian integer accesses at any address (`misaligned_access_features` of ppc64le, which needs aligned doublewords (`aligned_access_bytes` 8) without it: bytes loaded one by one become one load) |
| `ANVIL_FEATURE_PPC_ISA300` | `isa-v30-instructions` | isa-v207-instructions | `maddld`, `cnttzw`/`cnttzd`, `modsw`/`modsd`/`moduw`/`modud`, `extswsli` |
| `ANVIL_FEATURE_PPC_ISA310` | `isa-v31-instructions` | isa-v30-instructions | `brw`/`brd`, `setbc`/`setbcr`/`setnbc`/`setnbcr` compare values and selects of 0 and 1 or -1 |
| `ANVIL_FEATURE_PPC_POPCNTB` | `popcntb` | | `popcntb` population counts |
| `ANVIL_FEATURE_PPC_POPCNTD` | `popcntd` | popcntb | `popcntw`/`popcntd` |
| `ANVIL_FEATURE_PPC_LDBRX` | `ldbrx` | | `ldbrx`/`stdbrx` |
| `ANVIL_FEATURE_PPC_ALTIVEC` | `altivec` | | vector lowering |
| `ANVIL_FEATURE_PPC_VSX` | `vsx` | altivec | vector lowering |
| `ANVIL_FEATURE_PPC_POWER8_VEC` | `power8-vector` | vsx | vector lowering, BCD sums |
| `ANVIL_FEATURE_PPC_POWER9_VEC` | `power9-vector` | power8-vector | zoned BCD, BCD conversions, FP selects (`xscmp*dp` + `xxsel`), bounds by a constant (`xsmaxcdp`/`xsmincdp`), `mtvsrws` |
| `ANVIL_FEATURE_PPC_DIRECT_MOVE` | `direct-move` | vsx | GPR splats and reductions into a GPR (`mtvsrd`/`mfvsrd`), BCD operands, int/FP conversions and bit casts (`mtfprd`, `mffprwz`...) |
| `ANVIL_FEATURE_PPC_POWER10_VEC` | `power10-vector` | power9-vector | FP constants (`xxspltidp`, `xxsplti32dx`, with PREFIXED); vectors planned (V14) |
| `ANVIL_FEATURE_PPC_GFXOPT` | `gfxopt` | | `fsel` selects (`stfiwx` not read: see LFIWAX) |
| `ANVIL_FEATURE_PPC_MFOCRF` | `mfocrf` | | a condition bit as 0/1 without isel |
| `ANVIL_FEATURE_PPC_LFIWAX` | `lfiwax` | | not read: `lfiwax`/`lfiwzx`/`stfiwx` are X-form only, so a conversion through memory would build the slot's address in a register first, no shorter than the store and doubleword load it replaces; POWER8 and later move directly |
| `ANVIL_FEATURE_PPC_PARTWORD_ATOMICS` | `partword-atomics` | | planned (byte/halfword atomics without the masked word loop) |
| `ANVIL_FEATURE_PPC_PREFIXED` | `prefixed` | | `pli`, `paddi`, prefixed loads and stores (34-bit constants and displacements) |
| `ANVIL_FEATURE_PPC_MFTB`, `_FPRND`, `_CMPB`, `_FCPSGN`, `_DFP`, `_HTM` | `mftb`, `fprnd`, `cmpb`, `fcpsgn`, `dfp`, `htm` | | (no reader yet) |
| `ANVIL_FEATURE_PPC_MMA` | `mma` | power10-vector | not used yet |
| `ANVIL_FEATURE_PPC_PCREL` | `pcrel` | prefixed | PC-relative ELFv2 code on ppc64le (`plwz sym@pcrel`, `pla`, `bl sym@notoc`, no TOC) |

#### z/Architecture Features

| Feature | Name | Needs | Read by |
|---|---|---|---|
| `ANVIL_FEATURE_ZARCH_IMMREL` | `immediate-relative` | | relative branches, `AHI`/`CHI`/`MHI`, the literal-pool base |
| `ANVIL_FEATURE_ZARCH_BFP` | `bfp` | | the FPR pools, IEEE floating point |
| `ANVIL_FEATURE_ZARCH_HFP_EXT` | `hfp-extensions` | | HFP conversions (`CDFR`, `CFDR`) |
| `ANVIL_FEATURE_ZARCH_LONGDISP` | `long-displacement` | | 20-bit displacements |
| `ANVIL_FEATURE_ZARCH_EIMM` | `extended-immediate` | | 32-bit immediates, `FLOGR` |
| `ANVIL_FEATURE_ZARCH_GIE` | `general-instructions-extension` | | storage-immediate moves and compares |
| `ANVIL_FEATURE_ZARCH_DISTINCT` | `distinct-ops` | | three-operand forms |
| `ANVIL_FEATURE_ZARCH_LOADSTORE` | `load-store-on-cond` | | `LOCGR` selects and compare values (`LOCR` on the S/390 target) |
| `ANVIL_FEATURE_ZARCH_POPCOUNT` | `population-count` | | `POPCNT` byte counts (`systemz_isa.c`) |
| `ANVIL_FEATURE_ZARCH_MISCEXT2` | `miscellaneous-extensions-2` | | `MGRK` |
| `ANVIL_FEATURE_ZARCH_MISCEXT3` | `miscellaneous-extensions-3` | | `NCRK`/`OCRK`/`NXRK`/`NNRK`/`NORK` and their `G` forms, `POPCNT` counting the whole register |
| `ANVIL_FEATURE_ZARCH_INTERLOCKED` | `interlocked-access1` | | atomic `LAA`/`LAAL`, `LAN`, `LAO`, `LAX` and their `G` forms (BACKENDS.md, "Atomics") |
| `ANVIL_FEATURE_ZARCH_FAST_SERIAL` | `fast-serialization` | | `BCR 14,0` serializing a sequentially consistent store or fence (z196 on, STFLE bit 45; `BCR 15,0` without) |
| `ANVIL_FEATURE_ZARCH_DFP`, `_HIGHWORD`, `_MISCEXT`, `_NNPA` | `dfp`, `high-word`, `miscellaneous-extensions`, `nnp-assist` | | (no reader yet) |
| `ANVIL_FEATURE_ZARCH_VECTOR` | `vector` | | the vector registers and lanes (`VL`, `VA*`, `VFADB`...; doc/MAINFRAME.md, "Vector facility") |
| `ANVIL_FEATURE_ZARCH_VECTOR_ENH1` | `vector-enhancements-1` | vector | single-precision lanes (`VFASB`...) and their sums |
| `ANVIL_FEATURE_ZARCH_VECTOR_ENH2`, `_ENH3` | `vector-enhancements-2`, `-3` | enh. 1, enh. 2 | planned (V1, V14) |
| `ANVIL_FEATURE_ZARCH_FPEXT` | `fp-extension` | bfp | planned (unsigned conversions `CELFBR`, `CLFDBR`...) |
| `ANVIL_FEATURE_ZARCH_LOADSTORE2` | `load-store-on-cond-2` | load-store-on-cond | `LOCGHI` (`LOCHI` on the S/390 target) selects of a 16-bit constant and compare values |
| `ANVIL_FEATURE_ZARCH_INTERLOCKED2` | `interlocked-access2` | interlocked-access1 | atomic `NI`/`OI`/`XI` of a constant byte whose result nothing reads |
| `ANVIL_FEATURE_ZARCH_HFPM` | `hfp-multiply-add` | | planned (V9 under HFP) |
| `ANVIL_FEATURE_ZARCH_EXECUTE_EXT` | `execute-extensions` | | planned (`EXRL` moves of a variable length) |
| `ANVIL_FEATURE_ZARCH_STRING`, `_CMPMVE` | `string`, `compare-and-move-extended` | | planned (V5 memory and string idioms) |
| `ANVIL_FEATURE_ZARCH_DFP_ZONED`, `_DFP_PACKED` | `dfp-zoned-conversion`, `dfp-packed-conversion` | dfp | planned (decimal conversions) |
| `ANVIL_FEATURE_ZARCH_LZRB` | `load-and-zero-rightmost-byte` | | planned (string scans) |
| `ANVIL_FEATURE_ZARCH_VECTOR_PD`, `_ENH`, `_ENH2`, `_ENH3` | `vector-packed-decimal`, `-enhancement`, `-enhancement-2`, `-enhancement-3` | vector, then each the previous | planned (decimal arithmetic in vector registers) |
| `ANVIL_FEATURE_ZARCH_64BIT` | `64bit` | | z/Architecture mode only: `LPGR`, `RLL`/`RLLG`, `FLOGR` and `POPCNT` (with their own features), `LRVR`/`LRVGR`/`LRV`/`LRVG`/`STRV`/`STRVG`, never for S/390 code |
| `ANVIL_FEATURE_ZARCH_MISCEXT4` | `miscellaneous-extensions-4` | | planned (V12 `BDEPG`/`BEXTG`/`CLZG`) |
| `ANVIL_FEATURE_ZARCH_FPR_GR` | `fpr-gr-transfer` | | `LDGR`/`LGDR` bitcasts between floating and general registers (z9 on, STFLE bit 41; z/Architecture code), a float's image through the high word; without it the linkage's image temporary (doc/MAINFRAME.md) |

#### ARM64 Features

The `.arch_extension` column is the name clang and GNU as share for the
extension, which the assembler must be told (`.arch_extension NAME` after
`.arch armv8-a`) before it takes the extension's instructions. A row whose
instructions the printer emits is marked `printed` in the feature table
(`src/core/cpu_table.c`), and the module header announces each such
extension the CPU has. The printed rows are `lse` and `rcpc` (the atomics
of doc/BACKENDS.md, "Atomics"), `dotprod` and `i8mm` (the dot products) and
`cssc` (scalar minimum and maximum); the rest of what the printer emits is
the Armv8.0 base and NEON, and the step that first prints another
extension's instructions (the V13 CRC and crypto forms) marks its row.

| Feature | Name | Needs | `.arch_extension` | Read by |
|---|---|---|---|---|
| `ANVIL_FEATURE_ARM64_NEON` | `simd` | | (in the base) | vector lowering (`arm64_vector.c`) |
| `ANVIL_FEATURE_ARM64_CRC32` | `crc` | | `crc` | planned (V13) |
| `ANVIL_FEATURE_ARM64_AES`, `_SHA1` | `aes`, `sha1` | simd | `aes`, - | planned (V13) |
| `ANVIL_FEATURE_ARM64_SHA256` | `sha2` | sha1 | `sha2` | planned (V13) |
| `ANVIL_FEATURE_ARM64_SHA3` | `sha3` | sha2 | `sha3` | planned (V13; EOR3/BCAX are three-input logic) |
| `ANVIL_FEATURE_ARM64_SM4` | `sm4` | simd | `sm4` | planned (V13) |
| `ANVIL_FEATURE_ARM64_ATOMICS` | `lse` | | `lse` | atomics: `ldadd`, `ldclr`, `ldeor`, `ldset`, `swp`, `cas` (`arm64_mir.c`) |
| `ANVIL_FEATURE_ARM64_LSE2` | `lse2` | | - | planned: 16-byte atomic LDP/STP |
| `ANVIL_FEATURE_ARM64_RCPC` | `rcpc` | | `rcpc` | acquire loads as `ldapr` (`arm64_mir.c`) |
| `ANVIL_FEATURE_ARM64_RCPC2`, `_RCPC3` | `rcpc2`, `rcpc3` | rcpc, rcpc2 | -, `rcpc3` | planned: acquire/release with offsets |
| `ANVIL_FEATURE_ARM64_RDM` | `rdm` | simd | `rdma` | planned (V10 rounding multiply-accumulate) |
| `ANVIL_FEATURE_ARM64_FP16` | `fp16` | | `fp16` | planned (half-precision lanes) |
| `ANVIL_FEATURE_ARM64_FHM` | `fp16fml` | fp16, simd | `fp16fml` | planned (half-precision widening sums) |
| `ANVIL_FEATURE_ARM64_DOTPROD` | `dotprod` | simd | `dotprod` | dot products: `sdot`, `udot` (`arm64_mir.c`) |
| `ANVIL_FEATURE_ARM64_I8MM`, `_BF16` | `i8mm`, `bf16` | simd | `i8mm`, `bf16` | I8MM: dot products, `usdot` (`arm64_mir.c`); BF16: planned (V10) |
| `ANVIL_FEATURE_ARM64_JSCVT`, `_FCMA` | `jscvt`, `fcma` | FCMA: simd | - | (no reader; no shared assembler name) |
| `ANVIL_FEATURE_ARM64_FLAGM` | `flagm` | | `flagm` | planned (V12 flag manipulation) |
| `ANVIL_FEATURE_ARM64_FRINTTS` | `frintts` | | - | planned (FP to integer conversions) |
| `ANVIL_FEATURE_ARM64_PAUTH`, `_BTI` | `pauth`, `bti` | | `pauth`, - | planned (branch protection at function entries) |
| `ANVIL_FEATURE_ARM64_CSSC` | `cssc` | | `cssc` | scalar minimum and maximum: `smin`, `smax`, `umin`, `umax` (`arm64_vector.c`); planned: abs, cnt, ctz (V12) |
| `ANVIL_FEATURE_ARM64_MOPS` | `mops` | | `mops` | planned (memory copy and set) |
| `ANVIL_FEATURE_ARM64_LS64` | `ls64` | | `ls64` | (no reader) |
| `ANVIL_FEATURE_ARM64_CPA` | `cpa` | | `cpa` | (no reader) |
| `ANVIL_FEATURE_ARM64_SVE` | `sve` | fp16 | `sve` | planned (V14) |
| `ANVIL_FEATURE_ARM64_SVE2`, `_SVE2P1`, `_SVE_BITPERM` | `sve2`, `sve2p1`, `sve2-bitperm` | sve, sve2, sve2 | `sve2`, `sve2p1`, `sve2-bitperm` | planned (V14) |
| `ANVIL_FEATURE_ARM64_SME`, `_SME2` | `sme`, `sme2` | bf16 and fp16, sme | `sme`, `sme2` | (no reader) |

#### x86/x86-64 Features

| Feature | Name | Needs | Read by |
|---|---|---|---|
| `ANVIL_FEATURE_X86_I486` | `i486` | | CMPXCHG/XADD atomics, BSWAP |
| `ANVIL_FEATURE_X86_CX8` | `cx8` | i486 | (CMPXCHG8B; no reader yet) |
| `ANVIL_FEATURE_X86_CMOV` | `cmov` | | i386 `cmov`, `fucomip` |
| `ANVIL_FEATURE_X86_MMX` | `mmx` | | (no reader) |
| `ANVIL_FEATURE_X86_SSE`, `_SSE2` | `sse`, `sse2` | SSE2: sse | i386 SSE FP and vectors |
| `ANVIL_FEATURE_X86_SSE3`, `_SSSE3`, `_SSE41`, `_SSE42` | `sse3`, `ssse3`, `sse4.1`, `sse4.2` | each the previous one | vector instruction table (`x86_sse_isa.c`) |
| `ANVIL_FEATURE_X86_POPCNT`, `_LZCNT` | `popcnt`, `lzcnt` | | `popcnt`, `lzcnt` bit counts (V12) |
| `ANVIL_FEATURE_X86_BMI1` | `bmi` | | `tzcnt` (V12); the other BMI1 forms planned (doc/REVIEW.md C9) |
| `ANVIL_FEATURE_X86_BMI2` | `bmi2` | | planned (doc/REVIEW.md C9) |
| `ANVIL_FEATURE_X86_MOVBE` | `movbe` | | `movbe` byte-reversed loads and stores |
| `ANVIL_FEATURE_X86_AVX`, `_AVX2`, `_FMA` | `avx`, `avx2`, `fma` | AVX: sse4.2; AVX2, FMA: avx | VEX forms, FMA3 (`x86_sse_isa.c`) |
| `ANVIL_FEATURE_X86_CX16` | `cx16` | cx8 | planned (C9); 64-bit mode only |
| `ANVIL_FEATURE_X86_SSE4A` | `sse4a` | sse3 | planned (C9) |
| `ANVIL_FEATURE_X86_F16C` | `f16c` | avx | planned (C9) |
| `ANVIL_FEATURE_X86_ADX` | `adx` | | planned (C9) |
| `ANVIL_FEATURE_X86_AES`, `_PCLMUL`, `_SHA`, `_GFNI` | `aes`, `pclmul`, `sha`, `gfni` | sse2 | planned (C9) |
| `ANVIL_FEATURE_X86_VAES` | `vaes` | avx2, aes | planned (C9) |
| `ANVIL_FEATURE_X86_VPCLMULQDQ` | `vpclmulqdq` | avx, pclmul | planned (C9) |
| `ANVIL_FEATURE_X86_AVX512F` | `avx512f` | avx2, fma, f16c | with VL, BW and DQ (all four): the EVEX forms on xmm and ymm registers, xmm16 to xmm31 on x86-64 (`x86_sse_isa.c`, `X86_EVEX_FEATURES`) |
| `ANVIL_FEATURE_X86_AVX512DQ`, `_VL` | `avx512dq`, `avx512vl` | avx512f | as AVX-512 F |
| `ANVIL_FEATURE_X86_AVX512CD`, `_VNNI`, `_IFMA`, `_VPOPCNTDQ` | `avx512cd`, `avx512vnni`, `avx512ifma`, `avx512vpopcntdq` | avx512f | planned (C9) |
| `ANVIL_FEATURE_X86_AVX512BW` | `avx512bw` | avx512f | as AVX-512 F |
| `ANVIL_FEATURE_X86_AVX512BF16`, `_FP16`, `_VBMI`, `_VBMI2`, `_BITALG` | `avx512bf16`, `avx512fp16`, `avx512vbmi`, `avx512vbmi2`, `avx512bitalg` | avx512bw | planned (C9) |
| `ANVIL_FEATURE_X86_AVXVNNI`, `_AVXIFMA`, `_AVXVNNIINT8` | `avxvnni`, `avxifma`, `avxvnniint8` | avx2 | planned (C9) |
| `ANVIL_FEATURE_X86_AVX10_1` | `avx10.1` | the Sapphire Rapids AVX-512 set (F, CD, BW, DQ, VL, VNNI, BF16, FP16, VBMI, VBMI2, BITALG, VPOPCNTDQ, IFMA) | planned (C9) |
| `ANVIL_FEATURE_X86_AVX10_2` | `avx10.2` | avx10.1 | planned (C9) |
| `ANVIL_FEATURE_X86_APX` | `apxf` | | planned (C9); 64-bit mode only |
| `ANVIL_FEATURE_X86_CMPCCXADD` | `cmpccxadd` | | planned (C9); 64-bit mode only |

The dependencies are those clang and GCC apply to `-m<feature>`, restricted
to instruction-set ones (SSE4.2 does not bring POPCNT here: it is a CPUID
bit of its own, and both compilers keep SSE4.2 under `-mno-popcnt`).

#### Feature dependencies

A feature's instructions extend those of the features it needs (the
"Needs" columns). Selecting a model applies its whole set;
`anvil_ctx_enable_feature` adds a feature with everything it needs, and
`anvil_ctx_disable_feature` removes a feature with everything that needs
it, so the effective set is always closed: a backend that reads one
feature may rely on the ones it needs.

#### m68k Features
- `ANVIL_FEATURE_M68K_MUL32` - `muls.l`/`mulu.l` 32x32->32
- `ANVIL_FEATURE_M68K_MUL64` - `muls.l`/`mulu.l` 32x32->64 into a register pair
- `ANVIL_FEATURE_M68K_DIV32` - `divs.l`/`divu.l` and their remainders
- `ANVIL_FEATURE_M68K_EXTB` - `extb.l`
- `ANVIL_FEATURE_M68K_FPU` - a floating-point unit
- `ANVIL_FEATURE_M68K_FPU_ROUNDING` - `fsadd`/`fdadd`-style single and double rounding forms
- `ANVIL_FEATURE_M68K_COLDFIRE` - the ColdFire ISA
- `ANVIL_FEATURE_M68K_ISA_B` - ColdFire ISA_B (`mvs`/`mvz`)
- `ANVIL_FEATURE_M68K_CAS` - `cas` compare-and-swap
- `ANVIL_FEATURE_M68K_UNALIGNED` - word and long accesses at odd addresses (68020 and later, ColdFire)
- `ANVIL_FEATURE_M68K_SCALED_INDEX` - `(d8,An,Xn*2)` and `(d8,An,Xn*4)` (68020 and later, CPU32, ColdFire)
- `ANVIL_FEATURE_M68K_SCALED_INDEX8` - `(d8,An,Xn*8)` (68020 and later, CPU32, ColdFire with an FPU)
- `ANVIL_FEATURE_M68K_BARREL_SHIFT` - shifts in a time independent of the count (68020 and later, CPU32, ColdFire)

## Value API

Functions for inspecting and querying values.

### anvil_value_get_type

```c
anvil_type_t *anvil_value_get_type(anvil_value_t *val);
```

Gets the type of a value.

**Parameters:**
- `val`: Value to query

**Returns:** Pointer to the value's type, or NULL if val is NULL.

### anvil_value_is_bool

```c
bool anvil_value_is_bool(anvil_value_t *val);
```

Checks whether a value has the first-class `i1` boolean type.

**Parameters:**
- `val`: Value to check

**Returns:** `true` for any `i1` value, including constants, PHIs, selects and
comparison results; `false` otherwise.

**Example:**
```c
anvil_value_t *cond = anvil_build_cmp_le(ctx, i, n, "cmp");
if (anvil_value_is_bool(cond)) {
    // Use directly in br_cond - no need to compare with zero
    anvil_build_br_cond(ctx, cond, body_block, end_block);
}
```

**Use case:** Avoid generating redundant `cmp x, 0` + `cset` sequences when the value is already a boolean from a comparison.

## Module API

Modules represent compilation units.

### anvil_module_create

```c
anvil_module_t *anvil_module_create(anvil_ctx_t *ctx, const char *name);
```

Creates a new module.

**Parameters:**
- `ctx`: Context
- `name`: Module name (used in generated code)

**Returns:** Pointer to new module, or NULL on failure.

**Example:**
```c
anvil_module_t *mod = anvil_module_create(ctx, "my_module");
```

### anvil_module_destroy

```c
void anvil_module_destroy(anvil_module_t *mod);
```

Destroys a module and all its contents (functions, globals).

**Parameters:**
- `mod`: Module to destroy

### anvil_module_codegen

```c
anvil_error_t anvil_module_codegen(anvil_module_t *mod, char **output, size_t *len);
```

Generates assembly code for the entire module.

**Parameters:**
- `mod`: Module to generate code for
- `output`: Pointer to receive allocated output string
- `len`: Pointer to receive output length (optional, can be NULL)

**Returns:** `ANVIL_OK` on success, error code on failure.

**Note:** Caller must free the output string with `free()`.

**Example:**
```c
char *asm_code = NULL;
size_t len = 0;
anvil_error_t err = anvil_module_codegen(mod, &asm_code, &len);
if (err == ANVIL_OK) {
    printf("%s", asm_code);
    free(asm_code);
}
```

### anvil_module_set_mem_routine / anvil_module_get_mem_routine

```c
bool anvil_module_set_mem_routine(anvil_module_t *mod, anvil_op_t operation, const char *name);
const char *anvil_module_get_mem_routine(const anvil_module_t *mod, anvil_op_t operation);
```

Registers the out-of-line routine code generation calls for a block memory
operation (`ANVIL_OP_MEM_COPY`, `_MOVE`, `_FILL` or `_COMPARE`) where the
target prefers a call: by default, a size known only at run time or a
constant size the straight expansion would need more than 8 accesses for.
With no routine (the default; `NULL` removes one) the operation is always
performed inline.  The routine's convention:

| Operation | Parameters | Result |
|-----------|------------|--------|
| copy, move | destination, source, size | ignored |
| fill | destination, the byte zero-extended to an `i32`, size | ignored |
| compare | first, second, size | `i32` with the sign of the order |

Pointers are `i8` pointers and the size an unsigned integer of the pointer's
width; this is the shape of the C library's `memcpy`, `memmove`, `memset`
and `memcmp`, which a C front end registers.  A copy routine must take
equal ranges, a copy of a range onto itself, which a copy may be.  ANVIL declares the routine
when the module has no symbol of that name; a function the module already
declares keeps its own type when it has three parameters of that shape
(otherwise the expansion stands in), and a routine is never called from
the function of its own name.  Returns false for another operation, a name
that is not an assembler symbol, or no memory.

### Module symbol lookup and enumeration

```c
anvil_value_t *anvil_module_lookup_symbol(const anvil_module_t *mod,
                                           const char *name);
size_t anvil_module_symbol_count(const anvil_module_t *mod);
anvil_value_t *anvil_module_symbol_at(const anvil_module_t *mod, size_t index);
anvil_module_t *anvil_value_get_module(const anvil_value_t *value);
```

Functions and globals occupy a single module namespace backed by an average
O(1) hash lookup. Enumeration is stable in insertion order for the module
lifetime. Compatible repeated external declarations return the original
symbol; a compatible declaration followed by a definition materializes the
same function/global identity. A duplicate definition, a global/function kind
collision, or an incompatible type/linkage fails with a context diagnostic.
The ownership getter returns the defining module for symbols, parameters and
inserted instruction results; context-wide constants return `NULL`.

## Function API

Functions contain basic blocks and have signatures.

### anvil_func_create

```c
anvil_func_t *anvil_func_create(anvil_module_t *mod, const char *name,
                                 anvil_type_t *type, anvil_linkage_t linkage);
```

Creates a new function. If a compatible external declaration already exists,
its parameters, entry block and body are materialized in place and the same
function/symbol identity is returned. Duplicate definitions are rejected.

Function and global names (definitions and declarations) are assembler
symbols: `[A-Za-z_][A-Za-z0-9_.$]*`, where well-formed UTF-8 characters of
U+0080 and above may also stand anywhere (a language's extended identifiers,
which the GNU syntax printers quote and HLASM renames: BACKENDS.md, "Symbol
spelling"); the constructors return NULL with `ANVIL_ERR_INVALID_ARG` for any
other name, ill-formed UTF-8 included. A front end whose names hold other
characters maps them itself. Block names may hold any character: the
printers' labels replace the others and add the block's index, so every label
is unique.

**Parameters:**
- `mod`: Parent module
- `name`: Function name
- `type`: Function type (created with `anvil_type_func`)
- `linkage`: Linkage type

**Returns:** Pointer to new function, or NULL on failure.

**Example:**
```c
anvil_type_t *i32 = anvil_type_i32(ctx);
anvil_type_t *params[] = { i32, i32 };
anvil_type_t *func_type = anvil_type_func(ctx, i32, params, 2, false);
anvil_func_t *func = anvil_func_create(mod, "add", func_type, ANVIL_LINK_EXTERNAL);
```

### anvil_func_declare

```c
anvil_func_t *anvil_func_declare(anvil_module_t *mod, const char *name,
                                  anvil_type_t *type);
anvil_func_t *anvil_func_declare_linkage(anvil_module_t *mod,
                                          const char *name,
                                          anvil_type_t *type,
                                          anvil_linkage_t linkage);
```

Declares an external function (no body, for linking/calling). Repeated
compatible declarations reuse the existing symbol, including declarations
that follow a compatible external or weak definition.
The linkage-aware form additionally represents internal/static and weak
declarations; use the same compatible linkage when supplying the definition.

**Returns:** Pointer to new function declaration, or NULL on failure.

### anvil_func_get_value

```c
anvil_value_t *anvil_func_get_value(anvil_func_t *func);
```

Gets a function as a `ptr<func>` value, for use as the callee of
`anvil_build_call_checked` or in relocatable VTables.

### anvil_type_func_cc

```c
anvil_type_t *anvil_type_func_cc(anvil_ctx_t *ctx, anvil_type_t *ret,
                                  anvil_type_t **params, size_t num_params,
                                  bool variadic, anvil_cc_t cc);
```

Creates an immutable function signature with a first-class calling convention.
`DEFAULT` and accepted C aliases are canonicalized for the selected target/ABI;
incompatible conventions are rejected. `anvil_type_func` is the DEFAULT wrapper,
and `anvil_type_func_cc_value` returns the effective convention. Calling
convention participates in function-type equality and therefore in `ptr<func>`
compatibility.

**Parameters:**
- `ctx`: Target-configured context
- `ret`, `params`, `num_params`, `variadic`: Function signature
- `cc`: Calling convention

### anvil_func_get_entry

```c
anvil_block_t *anvil_func_get_entry(anvil_func_t *func);
```

Gets the entry basic block of a function.

**Parameters:**
- `func`: Function

**Returns:** Entry block (automatically created with the function).

### anvil_func_get_param

```c
anvil_value_t *anvil_func_get_param(anvil_func_t *func, size_t index);
```

Gets a function parameter by index.

**Parameters:**
- `func`: Function
- `index`: Parameter index (0-based)

**Returns:** Parameter value, or NULL if index out of range.

**Example:**
```c
anvil_value_t *a = anvil_func_get_param(func, 0);  // First parameter
anvil_value_t *b = anvil_func_get_param(func, 1);  // Second parameter
```

### anvil_func_get_param_count

```c
size_t anvil_func_get_param_count(anvil_func_t *func);
```

Gets the number of parameters.

**Parameters:**
- `func`: Function

**Returns:** Number of parameters.

### anvil_func_get_name

```c
const char *anvil_func_get_name(anvil_func_t *func);
```

Gets the function name.

**Parameters:**
- `func`: Function

**Returns:** Function name string.

### anvil_func_set_effects / anvil_func_get_effects

```c
anvil_error_t anvil_func_set_effects(anvil_func_t *func, unsigned effects);
unsigned anvil_func_get_effects(const anvil_func_t *func);
```

The effects every call of `func` may have, a mask of `anvil_effect_t`.
Clearing a bit asserts, for every execution of the function and its
callees, that it never has that effect; `get` returns the mask set, or
`ANVIL_EFFECT_ALL` when none was (declarations and indirect calls assume
every effect).

| Bit | The call may |
|-----|--------------|
| `ANVIL_EFFECT_READ_MEMORY` | read memory |
| `ANVIL_EFFECT_WRITE_MEMORY` | write memory |
| `ANVIL_EFFECT_CAPTURE_POINTERS` | keep a pointer argument beyond the call |
| `ANVIL_EFFECT_MAY_TRAP` | trap, or do what is undefined for some operands (a faulting access, a division by zero, a shift by the width) |
| `ANVIL_EFFECT_MAY_UNWIND` | unwind |
| `ANVIL_EFFECT_MAY_NOT_RETURN` | not return: a nonlocal transfer, an exit, nontermination |
| `ANVIL_EFFECT_OBSERVABLE` | do what others observe (a volatile or atomic access) |

`READ_MEMORY` and `WRITE_MEMORY` cover any memory unless
`anvil_func_set_argument_memory_only` narrows them.
Memory nothing writes (a read-only global) and the function's own stack
frame (its variable arguments included) never count. A defined function needs no mask: from O2 on, while the
pass manager runs the module, the optimizer rules out the effects its body
cannot have ([OPTIMIZATION.md](OPTIMIZATION.md), "Call Effects"), and a call
assumes both.

### anvil_func_set_argument_memory_only / anvil_func_get_argument_memory_only

```c
anvil_error_t anvil_func_set_argument_memory_only(anvil_func_t *func, bool only);
bool anvil_func_get_argument_memory_only(const anvil_func_t *func);
```

Asserts (off by default) that every memory access of `func` and its callees
is based on its pointer arguments (any offset from one), as `strlen` reads
its string: the reads and writes its effects allow then reach only the
objects its arguments point into, and a call of it passes a store or load
elsewhere. A routine that reads or writes globals, `errno` or tables of its
own must not set it. Returns `ANVIL_ERR_INVALID_ARG` for a function not in
a module.

### anvil_func_set_tail_calls

```c
void anvil_func_set_tail_calls(anvil_func_t *func, bool enabled);
```

Permits tail calls in `func` (enabled by default). From `ANVIL_OPT_BASIC` a
call whose result the function returns unchanged may release the frame first
and jump to the callee (a sibling call, where the ABI and the call's convention
allow it: see [BACKENDS.md](BACKENDS.md)); from `ANVIL_OPT_STANDARD` a
self-recursive call in return position becomes a loop. Disable it for a
function whose frame must stay while its calls run: one calling a routine
that returns twice into it, or whose frames a debugger or a run-time walks.
A function with tail calls disabled is not inlined into one that has them.

**Parameters:**
- `func`: Function
- `enabled`: Whether calls may reuse the frame

### anvil_func_set_cold / anvil_func_set_noreturn

```c
void anvil_func_set_cold(anvil_func_t *func, bool cold);
bool anvil_func_is_cold(const anvil_func_t *func);
void anvil_func_set_noreturn(anvil_func_t *func, bool noreturn);
bool anvil_func_is_noreturn(const anvil_func_t *func);
```

A cold function rarely runs (an error reporter, a slow fallback); a noreturn
function never returns to its caller (it exits, traps or transfers control
elsewhere), and its calls have `ANVIL_EFFECT_MAY_NOT_RETURN`. Both are off by
default. A block calling either is cold for the branch probabilities
([OPTIMIZATION.md](OPTIMIZATION.md#branch-probabilities-and-block-frequencies)),
so the paths reaching it are unlikely and placed after the rest; the blocks
of an inlined copy of either, and the code after the inlined call, are
cold.

### anvil_func_set_loop_idioms

```c
void anvil_func_set_loop_idioms(anvil_func_t *func, bool enabled);
```

Permits loop idiom recognition in `func` (enabled by default): from
`ANVIL_OPT_STANDARD` a loop that only fills or copies memory one element per
pass becomes a block memory operation, which may be a call of the routine the
module registers (`anvil_module_set_mem_routine`). Disable it where loops must
stay loops, as in a front end's freestanding or no-builtin mode. A function
with the idioms disabled is not inlined into one that has them.

**Parameters:**
- `func`: Function
- `enabled`: Whether loops may become block memory operations

### anvil_func_set_fp_environment_access

```c
void anvil_func_set_fp_environment_access(anvil_func_t *func, bool accessed);
```

Whether `func` may read the floating-point environment: test the exception
flags its FP operations raise, change the rounding mode or unmask traps (C's
`FENV_ACCESS`). A new function takes the context's setting, not accessed
unless `anvil_ctx_set_fp_environment_access` said otherwise. Accessed, the FP
operations that touch the environment (arithmetic, square root, fused
multiply-add, conversions, compares) run only where and as often as the
program runs them (but that an equal compare merges into an earlier one where
no observable call between may clear the flag it raises): none is computed
ahead of a branch or dropped when its result goes unused, and a function
containing one is observable and may trap, so its calls keep their order
against other observable calls ([OPTIMIZATION.md](OPTIMIZATION.md), "Call
Effects"). Not accessed, they run in the default environment (round to
nearest, no trap enabled), so the optimizer treats them as pure: LICM may
hoist them out of a loop, if-conversion compute a compare ahead of a branch,
and DCE drops the unused ones. Hexadecimal FP (`ANVIL_FP_HFP`) keeps its
arithmetic and conversions in place either way (its exponent overflow
interrupts whatever the program masks), and its compares, which touch nothing
(no NaN), are pure either way. Accessed, a select on an FP compare is printed
only in forms raising the exceptions the compare and branch would (none that
raises the invalid exception on a quiet NaN; [BACKENDS.md](BACKENDS.md)).
That keeps a gap of the branches: they print the quiet compare for every
relation, so `<`, `<=`, `>` and `>=` raise nothing on a quiet NaN, where C
(Annex F) requires the invalid exception; until the ordered relations print
the signaling compares (doc/REVIEW.md R300), the selects match the branches,
not C. A function whose environment is accessed is not inlined into one
where it is not. Constant operands are folded in round to nearest under either setting,
and a folded operation raises no flag at run time.

**Parameters:**
- `func`: Function
- `accessed`: Whether the function may read the floating-point environment

## Block API

Basic blocks are sequences of instructions.

### anvil_block_create

```c
anvil_block_t *anvil_block_create(anvil_func_t *func, const char *name);
```

Creates a new basic block.

**Parameters:**
- `func`: Parent function
- `name`: Block name (used as label in generated code)

**Returns:** Pointer to new block, or NULL on failure.

**Example:**
```c
anvil_block_t *then_bb = anvil_block_create(func, "then");
anvil_block_t *else_bb = anvil_block_create(func, "else");
anvil_block_t *merge_bb = anvil_block_create(func, "merge");
```

### anvil_block_get_parent

```c
anvil_func_t *anvil_block_get_parent(anvil_block_t *block);
```

Gets the parent function of a block.

**Parameters:**
- `block`: Block

**Returns:** Parent function.

### anvil_block_get_name

```c
const char *anvil_block_get_name(anvil_block_t *block);
```

Gets the block name.

**Parameters:**
- `block`: Block

**Returns:** Block name string.

### anvil_block_set_branch_weights / anvil_block_set_branch_hint

```c
anvil_error_t anvil_block_set_branch_weights(anvil_block_t *block, const uint32_t *weights, size_t count);
size_t anvil_block_get_branch_weights(const anvil_block_t *block, uint32_t *weights, size_t capacity);
anvil_error_t anvil_block_set_branch_hint(anvil_block_t *block, size_t successor, anvil_branch_hint_t hint);
```

How often the conditional branch or switch ending `block` goes to each
successor, relative to one another (a profile's counts or any proportion).
A conditional branch takes two weights, the true successor's then the false
one's; a switch one per successor, the default's first, then each case's in
the order the cases were added. `ANVIL_ERR_INVALID_ARG` when the block ends
otherwise, the count differs or every weight is 0 (the old weights stay);
`ANVIL_ERR_NOMEM` without memory. The weights stay with their successors
through the passes that rewrite a branch in place: a pass that swaps a
branch's targets swaps them, one that turns the branch into a jump drops
them, a pass that builds a new terminator (loop unrolling, versioning,
invariant motion) gives it none, and adding a switch case after them drops
them. `anvil_block_get_branch_weights` copies up to
`capacity` of them and returns how many there are (0: none).

`anvil_block_set_branch_hint` says that `successor` (numbered as the
weights) is likely (`ANVIL_BRANCH_LIKELY`) or unlikely
(`ANVIL_BRANCH_UNLIKELY`): weights of `ANVIL_BRANCH_HINT_WEIGHT` (2000)
against 1. Without weights, static heuristics give the probabilities
([OPTIMIZATION.md](OPTIMIZATION.md#branch-probabilities-and-block-frequencies)).
The IR dump prints them after the branch (`; weights 1, 2000`).

**Example:**
```c
anvil_build_br_cond(ctx, failed, error_block, next_block);
anvil_block_set_branch_hint(anvil_get_insert_block(ctx), 0, ANVIL_BRANCH_UNLIKELY);
```

### anvil_block_has_terminator

```c
bool anvil_block_has_terminator(anvil_block_t *block);
```

Checks if a block has a terminator instruction (ret, br, or br_cond).

**Parameters:**
- `block`: Block to check

**Returns:** `true` if block has a terminator, `false` otherwise.

**Example:**
```c
/* Check before adding implicit return */
if (!anvil_block_has_terminator(current_block)) {
    anvil_build_ret_void(ctx);
}
```

## Type API

Types define the shape of values.

### Primitive Types

```c
anvil_type_t *anvil_type_void(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_i1(anvil_ctx_t *ctx);    // Boolean: 1 bit, 1-byte storage
anvil_type_t *anvil_type_i8(anvil_ctx_t *ctx);    // Signed 8-bit
anvil_type_t *anvil_type_i16(anvil_ctx_t *ctx);   // Signed 16-bit
anvil_type_t *anvil_type_i32(anvil_ctx_t *ctx);   // Signed 32-bit
anvil_type_t *anvil_type_i64(anvil_ctx_t *ctx);   // Signed 64-bit
anvil_type_t *anvil_type_u8(anvil_ctx_t *ctx);    // Unsigned 8-bit
anvil_type_t *anvil_type_u16(anvil_ctx_t *ctx);   // Unsigned 16-bit
anvil_type_t *anvil_type_u32(anvil_ctx_t *ctx);   // Unsigned 32-bit
anvil_type_t *anvil_type_u64(anvil_ctx_t *ctx);   // Unsigned 64-bit
anvil_type_t *anvil_type_f32(anvil_ctx_t *ctx);   // 32-bit float
anvil_type_t *anvil_type_f64(anvil_ctx_t *ctx);   // 64-bit double
```

`anvil_type_size(type)` reports byte-addressable storage size, while
`anvil_type_bit_width(type)` reports scalar semantic width. They intentionally
differ for `i1`: size is 1 byte and bit width is 1. The selected
`anvil_data_layout_t` exposes the same `i1` size/alignment contract explicitly.

### anvil_type_decimal

```c
anvil_type_t *anvil_type_decimal(anvil_ctx_t *ctx, anvil_decimal_encoding_t encoding, unsigned precision, unsigned scale);
anvil_type_t *anvil_type_decimal_packed(anvil_ctx_t *ctx, unsigned precision, unsigned scale);
anvil_type_t *anvil_type_decimal_zoned(anvil_ctx_t *ctx, unsigned precision, unsigned scale);
anvil_type_t *anvil_type_decimal_unsigned(anvil_ctx_t *ctx, anvil_decimal_encoding_t encoding, unsigned precision, unsigned scale);
bool anvil_type_decimal_is_signed(anvil_type_t *type);
```

A fixed-point decimal of `precision` digits, `scale` of them after the point:
`ANVIL_DECIMAL_PACKED`, `ANVIL_DECIMAL_ZONED` (IBM's zones) or
`ANVIL_DECIMAL_ZONED_ASCII`; the first three constructors make signed
decimals, `anvil_type_decimal_unsigned` one that holds a magnitude. Their
bytes are in IR.md, "Decimal Types"; `anvil_type_decimal_encoding`,
`_precision`, `_scale` and `_is_signed` read the type back. NULL when `scale`
exceeds `precision` or before a target is selected.

### anvil_type_ptr

```c
anvil_type_t *anvil_type_ptr(anvil_ctx_t *ctx, anvil_type_t *pointee);
```

Creates a pointer type.

**Parameters:**
- `ctx`: Context
- `pointee`: Type being pointed to

**Returns:** Pointer type.

**Example:**
```c
anvil_type_t *i32 = anvil_type_i32(ctx);
anvil_type_t *i32_ptr = anvil_type_ptr(ctx, i32);  // i32*
```

### anvil_type_array

```c
anvil_type_t *anvil_type_array(anvil_ctx_t *ctx, anvil_type_t *elem, size_t count);
```

Creates an array type.

**Parameters:**
- `ctx`: Context
- `elem`: Element type
- `count`: Number of elements

**Returns:** Array type.

**Example:**
```c
anvil_type_t *i32 = anvil_type_i32(ctx);
anvil_type_t *arr = anvil_type_array(ctx, i32, 10);  // [10 x i32]
```

### anvil_type_struct

```c
anvil_type_t *anvil_type_struct(anvil_ctx_t *ctx, const char *name,
                                 anvil_type_t **fields, size_t num_fields);
```

Creates and completes a literal struct when `name` is NULL, or creates and
completes an identified nominal struct when `name` is non-NULL. A nominal body
may be defined only once.

**Parameters:**
- `ctx`: Context
- `name`: Struct name (can be NULL for anonymous)
- `fields`: Array of field types
- `num_fields`: Number of fields

**Returns:** Struct type.

**Example:**
```c
anvil_type_t *fields[] = {
    anvil_type_i32(ctx),  // x
    anvil_type_i32(ctx),  // y
};
anvil_type_t *point = anvil_type_struct(ctx, "Point", fields, 2);
```

Recursive nominal types use the opaque-first API:

```c
anvil_type_t *node = anvil_type_named_struct(ctx, "Node");
anvil_type_t *fields[] = { anvil_type_i32(ctx), anvil_type_ptr(ctx, node) };
bool ok = anvil_type_struct_set_body(node, fields, 2, false);
```

A member may ask for more than its natural alignment (C's `_Alignas`):

```c
bool anvil_type_struct_set_body_aligned(anvil_type_t *type, anvil_type_t **fields, const size_t *aligns, size_t num_fields);
bool anvil_type_union_set_body_aligned(anvil_type_t *type, anvil_type_t **members, const size_t *aligns, size_t num_members);
```

`aligns[i]` is 0 (natural) or a power of two at least the member's natural
alignment; the member's offset, the record's alignment and its tail padding
follow it. A packed body takes no alignment.

`anvil_type_literal_struct(..., packed)` creates structural literal types.
`anvil_type_struct_field_count/type/offset`, `is_opaque`, `is_identified`,
`is_packed`, and `name` provide public introspection. Identified structs compare
nominally; literal structs compare structurally with cycle-safe equality.

### anvil_type_func

```c
anvil_type_t *anvil_type_func(anvil_ctx_t *ctx, anvil_type_t *ret,
                               anvil_type_t **params, size_t num_params,
                               bool variadic);
```

Creates a function type.

The explicit form `anvil_type_func_cc(ctx, ret, params, num_params, variadic,
cc)` makes the effective calling convention part of the type. The shorter form
above is a DEFAULT wrapper; DEFAULT and accepted C aliases are canonicalized at
construction and incompatible target/ABI combinations fail.

**Parameters:**
- `ctx`: Context
- `ret`: Return type
- `params`: Array of parameter types
- `num_params`: Number of parameters
- `variadic`: True if function accepts variable arguments

**Returns:** Function type.

**Example:**
```c
anvil_type_t *i32 = anvil_type_i32(ctx);
anvil_type_t *params[] = { i32, i32 };
anvil_type_t *func_type = anvil_type_func(ctx, i32, params, 2, false);
// int(int, int)
```

### Type Query Functions

```c
size_t anvil_type_size(anvil_type_t *type);
unsigned anvil_type_bit_width(const anvil_type_t *type);
size_t anvil_type_align(anvil_type_t *type);
size_t anvil_type_preferred_align(anvil_type_t *type);
bool anvil_type_is_void(const anvil_type_t *type);
bool anvil_type_is_bool(const anvil_type_t *type);
bool anvil_type_is_integer(const anvil_type_t *type);
bool anvil_type_is_floating(const anvil_type_t *type);
bool anvil_type_is_signed(const anvil_type_t *type);
bool anvil_type_is_pointer(const anvil_type_t *type);
bool anvil_type_is_union(const anvil_type_t *type);
bool anvil_types_equal(const anvil_type_t *lhs, const anvil_type_t *rhs);
```

The predicates are false for NULL. Derived types are not unique: two
constructions of `ptr<i32>`, or of one function type, may be different
pointers. `anvil_types_equal` compares them by structure (an identified struct
only equals itself); a front end uses it, for example, to tell whether a
callee's type is the one a call needs or a `bitcast` must convert it.

## IR Builder API

The IR builder creates instructions.

### Arithmetic Operations

```c
anvil_value_t *anvil_build_add(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                anvil_value_t *rhs, const char *name);
```
Integer or float addition.

```c
anvil_value_t *anvil_build_sub(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                anvil_value_t *rhs, const char *name);
```
Integer or float subtraction.

```c
anvil_value_t *anvil_build_mul(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                anvil_value_t *rhs, const char *name);
```
Integer or float multiplication.

```c
anvil_value_t *anvil_build_sdiv(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                 anvil_value_t *rhs, const char *name);
```
Signed integer division.

```c
anvil_value_t *anvil_build_udiv(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                 anvil_value_t *rhs, const char *name);
```
Unsigned integer division.

```c
anvil_value_t *anvil_build_smod(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                 anvil_value_t *rhs, const char *name);
```
Signed integer modulo (remainder).

```c
anvil_value_t *anvil_build_umod(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                 anvil_value_t *rhs, const char *name);
```
Unsigned integer modulo.

```c
anvil_value_t *anvil_build_neg(anvil_ctx_t *ctx, anvil_value_t *val,
                                const char *name);
```
Integer or float negation.

```c
anvil_value_t *anvil_build_abs(anvil_ctx_t *ctx, anvil_value_t *val,
                                const char *name);
```
Wrapping absolute value of an integer or of each lane of an integer vector
(the most negative value stays itself). Every integer scalar lowers on every
target; a vector lowers where the target prices ABS on its lanes or the
`(x ^ s) - s` sequence that replaces it (`anvil.h` lists the sign masks), and
the loop vectorizer prices either.

### Bitwise Operations

```c
anvil_value_t *anvil_build_and(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                anvil_value_t *rhs, const char *name);
```
Bitwise AND.

```c
anvil_value_t *anvil_build_or(anvil_ctx_t *ctx, anvil_value_t *lhs,
                               anvil_value_t *rhs, const char *name);
```
Bitwise OR.

```c
anvil_value_t *anvil_build_xor(anvil_ctx_t *ctx, anvil_value_t *lhs,
                                anvil_value_t *rhs, const char *name);
```
Bitwise XOR.

```c
anvil_value_t *anvil_build_not(anvil_ctx_t *ctx, anvil_value_t *val,
                                const char *name);
```
Bitwise NOT (complement).

```c
anvil_value_t *anvil_build_shl(anvil_ctx_t *ctx, anvil_value_t *val,
                                anvil_value_t *amt, const char *name);
```
Shift left.

```c
anvil_value_t *anvil_build_shr(anvil_ctx_t *ctx, anvil_value_t *val,
                                anvil_value_t *amt, const char *name);
```
Logical shift right (zero-fill).

```c
anvil_value_t *anvil_build_sar(anvil_ctx_t *ctx, anvil_value_t *val,
                                anvil_value_t *amt, const char *name);
```
Arithmetic shift right (sign-extend).

```c
anvil_value_t *anvil_build_ctpop(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
anvil_value_t *anvil_build_ctlz(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
anvil_value_t *anvil_build_cttz(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
```
The number of set bits, leading zero bits or trailing zero bits of an integer
(or of each lane of an integer vector), in its type. Zero counts its width:
`anvil_build_ctlz` of a `u32` 0 is 32.

```c
anvil_value_t *anvil_build_bswap(anvil_ctx_t *ctx, anvil_value_t *value, const char *name);
```
The bytes of a 16-, 32- or 64-bit integer (or of each lane) in reverse order.
Other widths and floating values are refused. Scalars work on every target;
a vector only where `anvil_vector_operation_cost` prices its lane form.
`anvil_vector_shape_cost(ctx, ANVIL_OP_BSWAP, type, ANVIL_VECTOR_SHAPE_LOAD)`
(or `ANVIL_VECTOR_SHAPE_STORE`) tells whether the target loads (stores) a
`type` with its bytes reversed; `anvil_vector_shape_is_scalar` is true for
the shapes of single values (`SCALAR`, `LOAD`, `STORE`).

### Comparison Operations

All comparison operations return an `i1` (boolean) value.

```c
// Signed comparisons
anvil_value_t *anvil_build_cmp_eq(ctx, lhs, rhs, name);   // Equal
anvil_value_t *anvil_build_cmp_ne(ctx, lhs, rhs, name);   // Not equal
anvil_value_t *anvil_build_cmp_lt(ctx, lhs, rhs, name);   // Less than
anvil_value_t *anvil_build_cmp_le(ctx, lhs, rhs, name);   // Less or equal
anvil_value_t *anvil_build_cmp_gt(ctx, lhs, rhs, name);   // Greater than
anvil_value_t *anvil_build_cmp_ge(ctx, lhs, rhs, name);   // Greater or equal

// Unsigned comparisons
anvil_value_t *anvil_build_cmp_ult(ctx, lhs, rhs, name);  // Unsigned less than
anvil_value_t *anvil_build_cmp_ule(ctx, lhs, rhs, name);  // Unsigned less or equal
anvil_value_t *anvil_build_cmp_ugt(ctx, lhs, rhs, name);  // Unsigned greater than
anvil_value_t *anvil_build_cmp_uge(ctx, lhs, rhs, name);  // Unsigned greater or equal
```

Floating-point comparisons require an explicit IEEE-754 predicate and return
`i1`:

```c
anvil_value_t *anvil_build_fcmp(anvil_ctx_t *ctx,
                                anvil_fcmp_pred_t predicate,
                                anvil_value_t *lhs, anvil_value_t *rhs,
                                const char *name);
```

`anvil_fcmp_pred_t` contains `FALSE`, ordered `OEQ/OGT/OGE/OLT/OLE/ONE/ORD`,
unordered `UEQ/UGT/UGE/ULT/ULE/UNE/UNO`, and `TRUE`. Invalid predicates or
non-floating/mismatched operands fail before allocating or inserting IR.

### Memory Operations

```c
anvil_value_t *anvil_build_alloca(anvil_ctx_t *ctx, anvil_type_t *type,
                                   const char *name);
```
Allocates space on the stack. Returns a pointer to the allocated space.

```c
anvil_value_t *anvil_build_alloca_aligned(anvil_ctx_t *ctx, anvil_type_t *type, size_t align, const char *name);
```
The same aligned to `align` (0: the type's alignment; otherwise a power of
two at least the type's). Code generation fails for an alignment beyond
`anvil_ctx_max_stack_alignment`.

```c
anvil_value_t *anvil_build_alloca_dyn(anvil_ctx_t *ctx, anvil_type_t *type,
                                       anvil_value_t *count, const char *name);
anvil_value_t *anvil_build_alloca_dyn_aligned(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *count, size_t align, const char *name);
```
Dynamic-size stack allocation. Reserves a stack area sized to `count * sizeof(type)`;
the aligned form aligns it to `align` (as `anvil_build_alloca_aligned`, up to
`anvil_ctx_max_stack_alignment` on every target: the address rounds up within
an area enlarged by the distance from the stack's alignment).

```c
anvil_value_t *anvil_build_stack_save(anvil_ctx_t *ctx, const char *name);
bool anvil_build_stack_restore(anvil_ctx_t *ctx, anvil_value_t *saved);
```
`anvil_build_stack_save` returns the current extent of the dynamic stack as
an `i8*`; `anvil_build_stack_restore` releases every dynamic allocation made
since the save that defined `saved`, which must come from a
`anvil_build_stack_save` of the same function (the call checks only that it
is a usable `i8*`). A front end saves before a variable-length object's scope and
restores on each exit from it (doc/IR.md, "stack_save / stack_restore").

```c
anvil_value_t *anvil_build_load(anvil_ctx_t *ctx, anvil_type_t *type,
                                 anvil_value_t *ptr, const char *name);
```
Loads a value of `type` from memory.

```c
bool anvil_build_store(anvil_ctx_t *ctx, anvil_value_t *val,
                       anvil_value_t *ptr);
```
Stores a value to memory. Returns whether the checked void instruction was
created and inserted successfully.

```c
anvil_value_t *anvil_build_masked_load(anvil_ctx_t *ctx, anvil_type_t *vector_type, anvil_value_t *ptr, anvil_value_t *control, const char *name);
bool anvil_build_masked_store(anvil_ctx_t *ctx, anvil_value_t *value, anvil_value_t *ptr, anvil_value_t *control);
```
A load of the lanes of `vector_type` that `control` selects from `ptr` (a
pointer to that vector type), the other lanes zero, and a store of the
selected lanes of `value`. `control` is a 32- or 64-bit integer count from 0
to the lane count, selecting the first `count` lanes (a larger count is undefined), or the
vector's lane mask (`anvil_type_vector_mask`), selecting the lanes that are
all ones. Unselected lanes touch no memory, so they cannot fault (a loop's last
partial vector). Wrong types are refused (NULL, false). Available only where
`anvil_vector_shape_cost` prices the form for the vector type: a count as
`ANVIL_VECTOR_SHAPE_UNIFORM`, a mask as `ANVIL_VECTOR_SHAPE_LANES`.

```c
typedef struct {
    size_t alignment;
    bool is_volatile;
    const anvil_alias_class_t *alias_class;
} anvil_memory_access_t;

anvil_value_t *anvil_build_load_ex(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *ptr,
                                  const anvil_memory_access_t *access, const char *name);
bool anvil_build_store_ex(anvil_ctx_t *ctx, anvil_value_t *val, anvil_value_t *ptr,
                          const anvil_memory_access_t *access);
```
The same with the access's attributes: an alignment the caller guarantees
(0: the type's), volatility, and an alias class (NULL: none).

```c
anvil_alias_class_t *anvil_alias_class_create(anvil_ctx_t *ctx, anvil_alias_class_t *parent, const char *name);
const char *anvil_alias_class_name(const anvil_alias_class_t *alias_class);
bool anvil_alias_class_contains(const anvil_alias_class_t *outer, const anvil_alias_class_t *inner);
```
Alias classes describe the memory a front end's accesses touch, as a tree it
declares: `anvil_alias_class_create` makes a class inside `parent`, or the
root of a new tree when `parent` is NULL (NULL on an allocation failure or a
parent of another context); classes live as long as their context. A class
contains itself and its descendants; two classes of one tree, neither
containing the other, are disjoint. The front end promises, as it does an
alignment, that a load never reads bytes a store of a disjoint class wrote
last, so a load or a value kept for one may pass such a store
(`anvil_memory_alias_class`, `anvil_analysis.h`, answers NO for the pair
where the addresses alone leave it open). The promise orders a store before
a later load only: memory may change class between two stores, or between a
load and a later store, so passes never reorder those by classes. An access
without a class, or with a class of another tree, may touch any memory. Only
loads and stores carry a class. The IR dump prints a class as `class(name)`.

```c
anvil_value_t *anvil_build_gep(anvil_ctx_t *ctx, anvil_type_t *type,
                                anvil_value_t *ptr,
                                anvil_value_t **indices, size_t num_indices,
                                const char *name);
```
Typed Get Element Pointer. `type` is the source element type and must match the
base address: what a pointer points to, or a global's value type (a global of
type `ptr<i32>` takes source `ptr<i32>`, as loads and stores of it do). At least
one index is required. The first index steps over source
objects (`index * sizeof(type)`); later indices descend arrays or structs.
Array indices may be dynamic. Struct indices must be in-range integer constants.
The result pointer type is inferred from the final walked element.

For `ptr<[4 x i64]> %p`, element 2 is built with source `[4 x i64]` and indices
`[0, 2]`, not with the legacy ambiguous `i64`/single-index form.

```c
anvil_value_t *anvil_build_struct_gep(anvil_ctx_t *ctx, anvil_type_t *struct_type,
                                       anvil_value_t *ptr, unsigned field_idx,
                                       const char *name);
```
Computes the address of struct field `field_idx` (fixed offset). `ptr` must have
type `ptr<struct_type>` and the result is `ptr<field_type>`.

```c
typedef struct {
    size_t dst_align;   /* what the first pointer is a multiple of: a power of two, 0 or 1 for nothing known */
    size_t src_align;   /* the second pointer's (unused by a fill) */
    bool is_volatile;
} anvil_mem_op_attrs_t;

bool anvil_build_mem_copy(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size,
                          const anvil_mem_op_attrs_t *attrs);
bool anvil_build_mem_move(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size,
                          const anvil_mem_op_attrs_t *attrs);
bool anvil_build_mem_fill(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_value_t *value, anvil_value_t *size,
                          const anvil_mem_op_attrs_t *attrs);
anvil_value_t *anvil_build_mem_compare(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *size,
                                       const anvil_mem_op_attrs_t *attrs, const char *name);
```
Block memory operations on `size` bytes (an integer, constant or not): a
copy of ranges that are the same or do not overlap, a move of ranges that
may, a fill with an `i8`/`u8` value, and a compare whose `i32` result has the
sign of the first differing byte read unsigned (zero for equal ranges).  The
pointers are pointer values or data globals; `attrs` may be NULL.  The
builders refuse other operand types and alignments that are not powers of
two, and insert nothing then.  [IR.md](IR.md#block-memory-operations) gives the semantics and
how code generation lowers them.

**Example:**
```c
// Allocate an i32
anvil_value_t *ptr = anvil_build_alloca(ctx, anvil_type_i32(ctx), "x");

// Store 42 to it
anvil_value_t *val = anvil_const_i32(ctx, 42);
anvil_build_store(ctx, val, ptr);

// Load it back
anvil_value_t *loaded = anvil_build_load(ctx, anvil_type_i32(ctx), ptr, "loaded");
```

### Control Flow Operations

```c
bool anvil_build_br(anvil_ctx_t *ctx, anvil_block_t *dest);
```
Unconditional branch to a block.

```c
bool anvil_build_br_cond(anvil_ctx_t *ctx, anvil_value_t *cond,
                         anvil_block_t *then_block,
                         anvil_block_t *else_block);
```
Conditional branch. If `cond` is true, branches to `then_block`, otherwise to `else_block`.

```c
bool anvil_build_call_checked(anvil_ctx_t *ctx, anvil_value_t *callee,
                               anvil_value_t **args, size_t num_args,
                               const char *name, anvil_value_t **result);
```
Calls a function directly or indirectly. The signature and effective calling
convention are derived only from the callee's `func`/`ptr<func>` type; fixed
arguments and variadic arity are checked before allocation. `result` may be
NULL. When supplied it is cleared first and remains NULL for a successful void
call, while the boolean return reports success without ambiguity.

```c
anvil_instr_t *anvil_build_switch(anvil_ctx_t *ctx, anvil_value_t *value,
                                  anvil_block_t *default_block);
bool anvil_switch_add_case(anvil_instr_t *switch_instr,
                           anvil_value_t *case_value, anvil_block_t *dest);
```
Builds a multi-way switch on `value`, falling through to `default_block`; add cases
with `anvil_switch_add_case`.

```c
bool anvil_build_ret(anvil_ctx_t *ctx, anvil_value_t *val);
```
Returns a value from the function.

```c
bool anvil_build_ret_void(anvil_ctx_t *ctx);
```
Returns void from the function.

**Example:**
```c
// if (a > b) { return a; } else { return b; }
anvil_block_t *then_bb = anvil_block_create(func, "then");
anvil_block_t *else_bb = anvil_block_create(func, "else");

anvil_value_t *cmp = anvil_build_cmp_gt(ctx, a, b, "cmp");
anvil_build_br_cond(ctx, cmp, then_bb, else_bb);

anvil_set_insert_point(ctx, then_bb);
anvil_build_ret(ctx, a);

anvil_set_insert_point(ctx, else_bb);
anvil_build_ret(ctx, b);
```

### Type Conversion Operations

```c
anvil_value_t *anvil_build_trunc(anvil_ctx_t *ctx, anvil_value_t *val,
                                  anvil_type_t *type, const char *name);
```
Truncates to a smaller integer type.

```c
anvil_value_t *anvil_build_zext(anvil_ctx_t *ctx, anvil_value_t *val,
                                 anvil_type_t *type, const char *name);
```
Zero-extends to a larger integer type.

```c
anvil_value_t *anvil_build_sext(anvil_ctx_t *ctx, anvil_value_t *val,
                                 anvil_type_t *type, const char *name);
```
Sign-extends to a larger integer type.

```c
anvil_value_t *anvil_build_bitcast(anvil_ctx_t *ctx, anvil_value_t *val,
                                    anvil_type_t *type, const char *name);
```
Reinterprets bits as a different type (same size required).

```c
anvil_value_t *anvil_build_ptrtoint(anvil_ctx_t *ctx, anvil_value_t *val,
                                     anvil_type_t *type, const char *name);
```
Converts pointer to integer.

```c
anvil_value_t *anvil_build_inttoptr(anvil_ctx_t *ctx, anvil_value_t *val,
                                     anvil_type_t *type, const char *name);
```
Converts integer to pointer.

The integer and floating-point conversions also take vectors, converting
lane by lane into a vector of as many lanes (doc/IR.md "Conversions").

### Lane Operations

```c
anvil_value_t *anvil_build_widen(anvil_ctx_t *ctx, anvil_op_t cast, anvil_value_t *vector, bool high, anvil_type_t *type, const char *name);
anvil_value_t *anvil_build_narrow(anvil_ctx_t *ctx, anvil_op_t cast, anvil_value_t *low, anvil_value_t *high, anvil_type_t *type,
                                  const char *name);
```
`anvil_build_widen` converts the low half of `vector`'s lanes (or the high
half when `high`) by `cast` into lanes twice as wide: `type` is a vector of
the same size with half the lanes. `cast` is `ANVIL_OP_ZEXT`, `SEXT`,
`FPEXT`, `SITOFP`, `UITOFP`, `FPTOSI` or `FPTOUI`. `anvil_build_narrow`
converts the lanes of `low` then those of `high` (one vector type) into
lanes half as wide: `type` has the same size and twice the lanes, and `cast`
is `ANVIL_OP_TRUNC`, `FPTRUNC`, `FPTOSI`, `FPTOUI`, `SITOFP` or `UITOFP`.
Each lane follows the scalar cast's rules for the two lane types; other
shapes fail before inserting IR. They are legal where the target prices
`cast` on `type` in the shape `ANVIL_VECTOR_SHAPE_WIDEN_LOW`, `WIDEN_HIGH`
or `NARROW` (`anvil_vector_shape_cost`); the operations are
`ANVIL_OP_WIDEN_LOW`, `ANVIL_OP_WIDEN_HIGH` and `ANVIL_OP_NARROW`
(doc/IR.md).

```c
anvil_value_t *anvil_build_min_max(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *lhs, anvil_value_t *rhs, const char *name);
```
The smaller or larger of two integers of one type, scalar or vector, signed
or unsigned (`op`: `ANVIL_OP_SMIN`, `SMAX`, `UMIN`, `UMAX`). Legal where the
target prices it (`ANVIL_VECTOR_SHAPE_SCALAR` for a scalar); a front end
that cannot rely on that writes the select of a comparison, which the
optimizer turns into the operation where the target has it.

```c
anvil_value_t *anvil_build_accumulate(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *acc, anvil_value_t *lanes, const char *name);
anvil_value_t *anvil_build_dot_accumulate(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *acc, anvil_value_t *a, anvil_value_t *b,
                                          const char *name);
```
`anvil_build_accumulate` adds the lanes of `lanes` (an integer vector of
`acc`'s size with 2, 4 or 8 times its lanes), zero- or sign-extended
(`op`: `ANVIL_OP_ACCUM_ZEXT`, `ACCUM_SEXT`), into the integer vector `acc`.
`anvil_build_dot_accumulate` adds the products of the lanes of `a` and `b`
(one integer vector type, `acc`'s size with 2 or 4 times its lanes), each
lane extended to `acc`'s lane width first: both zero-extended
(`ANVIL_OP_DOT_ZEXT`), both sign-extended (`DOT_SEXT`), or `a`'s zero- and
`b`'s sign-extended (`DOT_ZEXT_SEXT`); products and sums wrap at `acc`'s
lane width. Which lanes add into which lane of `acc` is the target's choice:
only the sum of the result's lanes is defined, which is what a reduction
needs (`anvil_build_reduce`). They are legal where the target prices `op`
on `acc`'s type in the shape for the ratio of the lane widths
(`anvil_vector_shape_cost`): `ANVIL_VECTOR_SHAPE_WIDEN2`, `WIDEN4` or
`WIDEN8` for an accumulation, `WIDEN2` or `WIDEN4` for a dot product;
other shapes fail before inserting IR (doc/IR.md). A form of a valid shape
the target does not price passes the builder and the verifier and fails
at code generation (doc/REVIEW.md V10, the legalization of unpriced
operations).

### PHI and Select

```c
anvil_value_t *anvil_build_phi(anvil_ctx_t *ctx, anvil_type_t *type,
                                const char *name);
```
Creates a PHI node for SSA form.

```c
bool anvil_phi_add_incoming(anvil_value_t *phi, anvil_value_t *val,
                            anvil_block_t *block);
```
Adds an incoming value to a PHI node.

```c
anvil_value_t *anvil_build_select(anvil_ctx_t *ctx, anvil_value_t *cond,
                                   anvil_value_t *then_val,
                                   anvil_value_t *else_val, const char *name);
```
Selects between two values based on a condition (like ternary operator).

**Example:**
```c
// PHI node for loop variable
anvil_set_insert_point(ctx, loop_header);
anvil_value_t *i = anvil_build_phi(ctx, anvil_type_i32(ctx), "i");
anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry_block);
anvil_phi_add_incoming(i, i_next, loop_body);
```

### Decimal operations

```c
anvil_value_t *anvil_build_decimal_add(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *a,
                                       anvil_type_t *a_type, anvil_value_t *b, anvil_type_t *b_type, const char *name);
/* and anvil_build_decimal_sub, _mul, _div */
anvil_value_t *anvil_build_decimal_move(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *src,
                                        anvil_type_t *src_type, const char *name);
anvil_value_t *anvil_build_decimal_compare(anvil_ctx_t *ctx, anvil_value_t *a, anvil_type_t *a_type, anvil_value_t *b,
                                           anvil_type_t *b_type, const char *name);
anvil_value_t *anvil_build_decimal_to_int(anvil_ctx_t *ctx, anvil_value_t *src, anvil_type_t *src_type, const char *name);
anvil_value_t *anvil_build_decimal_from_int(anvil_ctx_t *ctx, anvil_value_t *dst, anvil_type_t *dst_type, anvil_value_t *value,
                                            const char *name);
```
Arithmetic, conversion and comparison of decimals in storage: each operand is
a pointer and the decimal type (`anvil_type_decimal*`) it holds, of 31 digits
at most (18 for `to_int` and `from_int`). The arithmetic and `move` return an
`i32` that is nonzero when high-order digits were lost (or `div`'s divisor
is zero); `compare` returns -1, 0 or 1; `to_int` an `i64` of the digits
(value × 10^scale), `from_int` takes one. The semantics, the run-time
routines the operations call (`runtime/anvil_decimal.c`, which the program
links) and the targets that use decimal instructions instead are in
IR.md, "Decimal Arithmetic". NULL for an operand of another kind or past
those digits.

**Example:**
```c
anvil_type_t *amount = anvil_type_decimal_packed(ctx, 9, 2);   /* PIC S9(7)V99 COMP-3 */
anvil_type_t *rate = anvil_type_decimal(ctx, ANVIL_DECIMAL_ZONED_ASCII, 5, 4);
anvil_value_t *lost = anvil_build_decimal_mul(ctx, total, amount, price, amount, discount, rate, "lost");
```

## Constants API

```c
anvil_value_t *anvil_const_i1(anvil_ctx_t *ctx, bool val);
anvil_value_t *anvil_const_i8(anvil_ctx_t *ctx, int8_t val);
anvil_value_t *anvil_const_i16(anvil_ctx_t *ctx, int16_t val);
anvil_value_t *anvil_const_i32(anvil_ctx_t *ctx, int32_t val);
anvil_value_t *anvil_const_i64(anvil_ctx_t *ctx, int64_t val);
anvil_value_t *anvil_const_u8(anvil_ctx_t *ctx, uint8_t val);
anvil_value_t *anvil_const_u16(anvil_ctx_t *ctx, uint16_t val);
anvil_value_t *anvil_const_u32(anvil_ctx_t *ctx, uint32_t val);
anvil_value_t *anvil_const_u64(anvil_ctx_t *ctx, uint64_t val);
anvil_value_t *anvil_const_f32(anvil_ctx_t *ctx, float val);
anvil_value_t *anvil_const_f64(anvil_ctx_t *ctx, double val);
anvil_value_t *anvil_const_float_rounded(anvil_ctx_t *ctx, anvil_type_t *type, double value);
anvil_value_t *anvil_const_null(anvil_ctx_t *ctx, anvil_type_t *ptr_type);
anvil_value_t *anvil_const_zero(anvil_ctx_t *ctx, anvil_type_t *type);
anvil_value_t *anvil_const_string(anvil_ctx_t *ctx, const char *str);
anvil_value_t *anvil_const_string_of(anvil_ctx_t *ctx, anvil_type_t *byte_type, const char *str);
anvil_value_t *anvil_const_array(anvil_ctx_t *ctx, anvil_type_t *elem_type,
                                  anvil_value_t **elements, size_t num_elements);
anvil_value_t *anvil_const_struct(anvil_ctx_t *ctx, anvil_type_t *struct_type,
                                   anvil_value_t **fields, size_t num_fields);
anvil_value_t *anvil_const_symbol_addr(anvil_value_t *symbol);
anvil_value_t *anvil_const_gep(anvil_value_t *base,
                                anvil_type_t *source_type,
                                anvil_value_t **indices,
                                size_t num_indices);
anvil_value_t *anvil_const_ptr_cast(anvil_value_t *base, anvil_type_t *ptr_type);
```

`anvil_const_zero` is the zero of a sized scalar, pointer, decimal, array
or record type (vector types have no constants): `0`, `0.0`, the null
pointer or a decimal `0` for a scalar, and for an array or record one
constant of zero bytes (an initializer, or a member of one), which the
printers emit as zero fill (`.zero`, or `.bss` for a global it initializes
whole; `DC nX'00'` in HLASM) instead of one constant per element. An array
or record that holds a decimal is instead the aggregate of its members'
zeros: a decimal zero has a sign or zones, not zero bytes.

`anvil_const_f32` takes a `float`, so its value is binary32's; on a target whose single format is
not binary32 (HFP short under `ANVIL_FP_HFP`) code generation rounds it once more, and binary32's
range bounds it. `anvil_const_float_rounded` makes an f32 or f64 constant (`type`) from a double
rounded once to the target's format of that width (`anvil_ctx_round_float`): on an IEEE target the
same constant as `anvil_const_f32((float)value)` or `anvil_const_f64(value)`; under HFP the nearest
HFP short or long value, with HFP short's whole range (1e40 included). It is the constant for a
source's floating literal (MCC makes its literals and floating initializers with it). It returns NULL
with `ANVIL_ERR_INVALID_ARG` for another type.

A string constant is a pointer to its NUL-terminated bytes: `i8` from
`anvil_const_string`, `i8` or `u8` from `anvil_const_string_of` (a
language whose character type is unsigned, such as C's `char` on AArch64
Linux, PowerPC and SystemZ).

**Example:**
```c
anvil_value_t *forty_two = anvil_const_i32(ctx, 42);
anvil_value_t *pi = anvil_const_f64(ctx, 3.14159265359);
anvil_value_t *null_ptr = anvil_const_null(ctx, anvil_type_ptr(ctx, anvil_type_i8(ctx)));

// Create array constant
anvil_value_t *elems[] = { anvil_const_i32(ctx, 1), anvil_const_i32(ctx, 2), anvil_const_i32(ctx, 3) };
anvil_value_t *arr = anvil_const_array(ctx, anvil_type_i32(ctx), elems, 3);
```

Scalar/numeric constant DAGs are context-wide. Symbol addresses and typed
constant GEPs are relocations owned by the symbol's exact module; arrays and
structs containing them inherit that ownership and reject mixed modules.
`anvil_const_gep` validates every integer index through the target DataLayout,
retains symbol provenance, and checks its signed byte addend against the target
address width. This is the supported representation for static VTables.
`anvil_const_ptr_cast` views such an address through another pointer type
(`(void *)&object`, or a function's address as a pointer to another function
type); with no index it needs no sized source type, so a function's address
casts as well.

## Global Variables API

### anvil_module_add_global

```c
anvil_value_t *anvil_module_add_global(anvil_module_t *mod, const char *name,
                                        anvil_type_t *type, anvil_linkage_t linkage);
```

Creates a global definition in the module. A preceding compatible extern
declaration is promoted in place; duplicate definitions are rejected. A
definition without an initializer is zero-filled on every target.

Use `anvil_module_declare_global(mod, name, type, linkage)` for an explicit
declaration with external, internal, weak, or common linkage. Repeated
compatible `COMMON` entries coalesce as one tentative symbol. The convenience
`anvil_module_add_extern()` remains equivalent to an external declaration.

**Parameters:**
- `mod`: Parent module
- `name`: Variable name
- `type`: Variable type
- `linkage`: Linkage type (ANVIL_LINK_INTERNAL or ANVIL_LINK_EXTERNAL)

**Returns:** Value representing the global variable (can be used with load/store).

**Example:**
```c
// Create a global integer counter
anvil_value_t *counter = anvil_module_add_global(mod, "counter", 
    anvil_type_i32(ctx), ANVIL_LINK_INTERNAL);

// Load from global
anvil_value_t *val = anvil_build_load(ctx, anvil_type_i32(ctx), counter, "val");

// Store to global
anvil_value_t *new_val = anvil_build_add(ctx, val, anvil_const_i32(ctx, 1), "inc");
anvil_build_store(ctx, new_val, counter);
```

### anvil_global_set_initializer

```c
bool anvil_global_set_initializer(anvil_value_t *global, anvil_value_t *init);
```

Sets the initializer for a global definition and reports success. The
initializer must be a same-context, same-type, well-formed acyclic constant
DAG; declarations and SSA instruction values are rejected.

**Parameters:**
- `global`: Global variable value (from `anvil_module_add_global`)
- `init`: Constant initializer value

**Example:**
```c
// Create initialized global array (lookup table)
anvil_type_t *i16 = anvil_type_i16(ctx);
anvil_type_t *arr_type = anvil_type_array(ctx, i16, 256);
anvil_value_t *lookup = anvil_module_add_global(mod, "lookup_table", arr_type, ANVIL_LINK_INTERNAL);

// Create array initializer
anvil_value_t *elems[256];
for (int i = 0; i < 256; i++) {
    elems[i] = anvil_const_i64(ctx, i * 2);  // Example: each element is i*2
}
anvil_value_t *init = anvil_const_array(ctx, i16, elems, 256);
anvil_global_set_initializer(lookup, init);
```

**Generated Code (ARM64 macOS):**
```asm
_lookup_table:
        .short 0
        .short 2
        .short 4
        ...
```

### anvil_global_set_alignment

```c
bool anvil_global_set_alignment(anvil_value_t *global, size_t align);
size_t anvil_global_alignment(const anvil_value_t *global);
```

Asks for more than the global's natural alignment: a power of two at least
its type's. `anvil_global_alignment` returns the alignment it is laid out
with, the larger of the two. Code generation fails for an alignment beyond
`anvil_ctx_max_global_alignment`. The IR dump prints it as `align(N)`.

### anvil_module_add_extern

```c
anvil_value_t *anvil_module_add_extern(anvil_module_t *mod, const char *name,
                                        anvil_type_t *type);
```

Declares an external global variable (defined elsewhere).

**Parameters:**
- `mod`: Parent module
- `name`: Variable name
- `type`: Variable type

**Returns:** Value representing the external global.

### Mainframe Backend Support

Global variables are fully supported on all mainframe backends (S/370, S/370-XA, S/390, z/Architecture):

| Type | HLASM Storage | Size |
|------|---------------|------|
| i8/u8 | `DS C` | 1 byte |
| i16/u16 | `DS H` | 2 bytes |
| i32/u32/ptr | `DS F` | 4 bytes |
| i64/u64 | `DS FD` | 8 bytes |
| f32 | `DS E` | 4 bytes |
| f64 | `DS D` | 8 bytes |

**Generated Code Example (S/370):**
```hlasm
*        Global variables (static)
COUNTER  DS    F                  Global variable

*        In function code:
         L     R15,COUNTER            Load from global
         ...
         ST    R2,COUNTER            Store to global
```

**Generated Code Example (z/Architecture, z10 and later):**
```hlasm
*        Global variables (static)
COUNTER  DS    F                  Global variable

*        In function code:
         LRL   R15,COUNTER            Load from global (relative long)
         ...
         STRL  R2,COUNTER             Store to global (relative long)
```

## Enumerations

### anvil_arch_t

```c
typedef enum {
    ANVIL_ARCH_X86,         // x86 32-bit (first enumerator, value 0)
    ANVIL_ARCH_X86_64,      // x86-64
    ANVIL_ARCH_S370,        // IBM S/370 (24-bit)
    ANVIL_ARCH_S370_XA,     // IBM S/370-XA (31-bit)
    ANVIL_ARCH_S390,        // IBM S/390 (31-bit)
    ANVIL_ARCH_ZARCH,       // IBM z/Architecture (64-bit)
    ANVIL_ARCH_PPC32,       // PowerPC 32-bit
    ANVIL_ARCH_PPC64,       // PowerPC 64-bit BE
    ANVIL_ARCH_PPC64LE,     // PowerPC 64-bit LE
    ANVIL_ARCH_ARM64,       // ARM64/AArch64
    ANVIL_ARCH_M68K,        // Motorola 68000 family and ColdFire
    ANVIL_ARCH_COUNT
} anvil_arch_t;
```

Both `ANVIL_ARCH_X86` and `ANVIL_ARCH_X86_64` are fully supported through the
MachineIR backend pipeline and honor multiple ABIs/calling conventions (see
`anvil_abi_t` and `anvil_cc_t`).

### anvil_error_t

```c
typedef enum {
    ANVIL_OK = 0,           // Success
    ANVIL_ERR_NOMEM,        // Out of memory
    ANVIL_ERR_INVALID_ARG,  // Invalid argument
    ANVIL_ERR_INVALID_TYPE, // Invalid/mismatched type
    ANVIL_ERR_INVALID_OP,   // Invalid operation
    ANVIL_ERR_NO_TARGET,    // No target set on the context
    ANVIL_ERR_NO_BACKEND,   // No backend for target architecture
    ANVIL_ERR_CODEGEN,      // Code generation error
    ANVIL_ERR_IO            // I/O error (e.g. writing output file)
} anvil_error_t;
```

### anvil_linkage_t

```c
typedef enum {
    ANVIL_LINK_INTERNAL,    // Static/internal linkage (not exported)
    ANVIL_LINK_EXTERNAL,    // External linkage (exported)
    ANVIL_LINK_WEAK,        // Weak linkage
    ANVIL_LINK_COMMON       // Common linkage
} anvil_linkage_t;
```

### anvil_abi_t

```c
typedef enum {
    ANVIL_ABI_DEFAULT,      // Default for architecture
    ANVIL_ABI_SYSV,         // System V ABI (Linux, BSD)
    ANVIL_ABI_DARWIN,       // Darwin/macOS (Mach-O, underscore prefix)
    ANVIL_ABI_WIN64,        // Windows x64 ABI
    ANVIL_ABI_MVS,          // IBM MVS and z/OS: ANVIL's arena linkage
    ANVIL_ABI_MVS_OS        // IBM MVS and z/OS: the standard OS linkage
} anvil_abi_t;
```

Set with `anvil_ctx_set_abi`. On x86_64 the SysV, Darwin, and Win64 variants are
all honored by the backend. The SystemZ HLASM targets (S/370, S/370-XA, S/390,
z/Architecture) take two linkages. `ANVIL_ABI_MVS`, the default, is ANVIL's
arena linkage, for calls among ANVIL code. `ANVIL_ABI_MVS_OS` is the standard
linkage of MVS and z/OS that GCCMVS, PDPCLIB, JCC, COBOL, PL/I and assembler
programs use, and AMODE 64 Metal C for integer and pointer arguments and
results (Metal C returns float, double and aggregate results in a buffer the
first parameter addresses, and keeps the NAB at 8 in AMODE 31): R13 the
save area (72 bytes, or the F4SA on z/Architecture), frames taken at the
next available byte the caller keeps, R1 the argument list, results in R15
(and R0) or F0 (doc/MAINFRAME.md, "The OS linkage of MVS and z/OS"). The
OS linkage spells external names as GCCMVS does (`__gtout` is `@@GTOUT`).
XPLINK is not supported.

### anvil_cc_t

```c
typedef enum {
    ANVIL_CC_DEFAULT,       // Default for target
    ANVIL_CC_CDECL,         // C calling convention
    ANVIL_CC_STDCALL,       // Windows stdcall
    ANVIL_CC_FASTCALL,      // Fastcall
    ANVIL_CC_SYSV,          // System V AMD64 ABI
    ANVIL_CC_WIN64,         // Windows x64
    ANVIL_CC_MVS,           // MVS linkage (mainframe): the arena's; under ANVIL_ABI_MVS_OS, ANVIL_CC_MVS_OS
    ANVIL_CC_MVS_OS,        // OS linkage: a list of the arguments' values
    ANVIL_CC_MVS_OS_REF     // OS linkage: a list of addresses, the last flagged
} anvil_cc_t;
```

Stored immutably in `ANVIL_TYPE_FUNC` through `anvil_type_func_cc`. The
constructor canonicalizes DEFAULT/C aliases and rejects target-incompatible
values: x86 supports cdecl/stdcall/fastcall, x86-64 selects SysV or Win64 from
the target ABI, ARM/PPC use their SysV ABI class, and the mainframes use MVS
(z/Architecture under `ANVIL_ABI_SYSV`: SysV, the s390x ELF ABI). Under
`ANVIL_ABI_MVS_OS` the default is `ANVIL_CC_MVS_OS` (a list of values, as C
compilers pass; `ANVIL_CC_MVS` names it too), and a function type may take `ANVIL_CC_MVS_OS_REF` (a list
of addresses, the last one's high-order bit set in AMODE 24 and 31, as
`CALL ...,VL`, COBOL and PL/I pass): a pointer argument is its own entry
(the storage it addresses passed by reference), another argument's entry
the address of a copy made for the call (by content). A definition of that
convention cannot be variadic. An integer result is extended to a register
and a function with no result returns zero, so the result register is a
return code (doc/MAINFRAME.md, "The OS linkage of MVS and z/OS").

### anvil_syntax_t

```c
typedef enum {
    ANVIL_SYNTAX_DEFAULT,   // Default for architecture
    ANVIL_SYNTAX_HLASM,     // IBM HLASM for mainframes
    ANVIL_SYNTAX_GAS        // GNU Assembler syntax
} anvil_syntax_t;
```

Set with `anvil_ctx_set_syntax`. HLASM is accepted only for mainframe targets
under their MVS linkages (on S/370 the printer keeps to Assembler XF's subset
of it: doc/MAINFRAME.md, "Assembler XF"); GAS is accepted only for x86, ARM64, PowerPC and
z/Architecture under `ANVIL_ABI_SYSV` (the backend's `abi_syntax` hook names
the syntax an ABI prints). Unsupported
target/syntax pairs are rejected without mutating the context or backend.

### anvil_type_kind_t

```c
typedef enum {
    ANVIL_TYPE_VOID,
    ANVIL_TYPE_I8,
    ANVIL_TYPE_I16,
    ANVIL_TYPE_I32,
    ANVIL_TYPE_I64,
    ANVIL_TYPE_U8,
    ANVIL_TYPE_U16,
    ANVIL_TYPE_U32,
    ANVIL_TYPE_U64,
    ANVIL_TYPE_F32,
    ANVIL_TYPE_F64,
    ANVIL_TYPE_DECIMAL,
    ANVIL_TYPE_PTR,
    ANVIL_TYPE_STRUCT,
    ANVIL_TYPE_ARRAY,
    ANVIL_TYPE_FUNC
} anvil_type_kind_t;
```

### anvil_op_t

```c
typedef enum {
    // Arithmetic
    ANVIL_OP_ADD,
    ANVIL_OP_SUB,
    ANVIL_OP_MUL,
    ANVIL_OP_SDIV,           // Signed division
    ANVIL_OP_UDIV,           // Unsigned division
    ANVIL_OP_SMOD,           // Signed modulo
    ANVIL_OP_UMOD,           // Unsigned modulo
    ANVIL_OP_NEG,

    // Bitwise
    ANVIL_OP_AND,
    ANVIL_OP_OR,
    ANVIL_OP_XOR,
    ANVIL_OP_NOT,
    ANVIL_OP_SHL,
    ANVIL_OP_SHR,            // Logical shift right
    ANVIL_OP_SAR,            // Arithmetic shift right

    // Comparison
    ANVIL_OP_CMP_EQ,
    ANVIL_OP_CMP_NE,
    ANVIL_OP_CMP_LT,
    ANVIL_OP_CMP_LE,
    ANVIL_OP_CMP_GT,
    ANVIL_OP_CMP_GE,
    ANVIL_OP_CMP_ULT,
    ANVIL_OP_CMP_ULE,
    ANVIL_OP_CMP_UGT,
    ANVIL_OP_CMP_UGE,

    // Memory
    ANVIL_OP_LOAD,
    ANVIL_OP_STORE,
    ANVIL_OP_ALLOCA,
    ANVIL_OP_GEP,            // Get element pointer (array indexing)
    ANVIL_OP_STRUCT_GEP,     // Get struct field pointer (fixed offset)

    // Control flow
    ANVIL_OP_BR,
    ANVIL_OP_BR_COND,
    ANVIL_OP_CALL,
    ANVIL_OP_RET,
    ANVIL_OP_SWITCH,

    // Type conversion
    ANVIL_OP_TRUNC,
    ANVIL_OP_ZEXT,
    ANVIL_OP_SEXT,
    ANVIL_OP_FPTRUNC,
    ANVIL_OP_FPEXT,
    ANVIL_OP_FPTOSI,
    ANVIL_OP_FPTOUI,
    ANVIL_OP_SITOFP,
    ANVIL_OP_UITOFP,
    ANVIL_OP_PTRTOINT,
    ANVIL_OP_INTTOPTR,
    ANVIL_OP_BITCAST,

    // Floating-point arithmetic
    ANVIL_OP_FADD,
    ANVIL_OP_FSUB,
    ANVIL_OP_FMUL,
    ANVIL_OP_FDIV,
    ANVIL_OP_FNEG,
    ANVIL_OP_FABS,
    ANVIL_OP_FCMP,

    // Misc
    ANVIL_OP_PHI,
    ANVIL_OP_SELECT,
    ANVIL_OP_NOP,

    // Lanes changing width (doc/IR.md)
    ANVIL_OP_WIDEN_LOW,
    ANVIL_OP_WIDEN_HIGH,
    ANVIL_OP_NARROW,

    // Integer minimum and maximum
    ANVIL_OP_SMIN,
    ANVIL_OP_SMAX,
    ANVIL_OP_UMIN,
    ANVIL_OP_UMAX,

    ANVIL_OP_COUNT
} anvil_op_t;
```

## Optimization API

The optimization API provides IR optimization passes. Include `<anvil/anvil_opt.h>`.

### anvil_ctx_set_opt_level

```c
anvil_error_t anvil_ctx_set_opt_level(anvil_ctx_t *ctx, anvil_opt_level_t level);
```

Sets the optimization level for the context.

**Parameters:**
- `ctx`: Context
- `level`: Optimization level (`ANVIL_OPT_NONE`, `ANVIL_OPT_BASIC`, `ANVIL_OPT_STANDARD`, `ANVIL_OPT_AGGRESSIVE`)

**Returns:** `ANVIL_OK` on success.

### anvil_ctx_get_opt_level

```c
anvil_opt_level_t anvil_ctx_get_opt_level(anvil_ctx_t *ctx);
```

Gets the current optimization level.

**Returns:** Current optimization level.

### anvil_ctx_get_pass_manager

```c
anvil_pass_manager_t *anvil_ctx_get_pass_manager(anvil_ctx_t *ctx);
```

Gets or creates the pass manager for the context.

**Returns:** Pass manager pointer.

### anvil_module_optimize

```c
anvil_error_t anvil_module_optimize(anvil_module_t *mod);
```

Runs all enabled optimization passes on the module.

**Parameters:**
- `mod`: Module to optimize

**Returns:** `ANVIL_OK` on success.

**Example:**
```c
anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
anvil_module_optimize(mod);
anvil_module_codegen(mod, &output, &len);
```

### anvil_pass_manager_create

```c
anvil_pass_manager_t *anvil_pass_manager_create(anvil_ctx_t *ctx);
```

Creates a new pass manager.

**Returns:** Pass manager pointer, or NULL on failure.

### anvil_pass_manager_destroy

```c
void anvil_pass_manager_destroy(anvil_pass_manager_t *pm);
```

Destroys a pass manager.

### anvil_pass_manager_set_level

```c
anvil_error_t anvil_pass_manager_set_level(anvil_pass_manager_t *pm,
                                            anvil_opt_level_t level);
```

Sets optimization level, enabling/disabling passes accordingly.

### anvil_pass_manager_enable

```c
anvil_error_t anvil_pass_manager_enable(anvil_pass_manager_t *pm,
                                         anvil_pass_id_t pass);
```

Enables a specific optimization pass.

### anvil_pass_manager_set_iteration_limit

```c
anvil_error_t anvil_pass_manager_set_iteration_limit(
    anvil_pass_manager_t *pm, unsigned limit);
unsigned anvil_pass_manager_get_iteration_limit(
    const anvil_pass_manager_t *pm);
```

Sets or reads the fixpoint iteration bound. The default is 10. A zero limit is
rejected and leaves the previous value unchanged. Reaching the bound while a
pass still reports changes returns `ANVIL_PASS_RUN_ERROR`.

### anvil_pass_manager_disable

```c
anvil_error_t anvil_pass_manager_disable(anvil_pass_manager_t *pm,
                                          anvil_pass_id_t pass);
```

Disables a specific optimization pass.

### anvil_pass_get_info, anvil_pass_find

```c
const anvil_pass_info_t *anvil_pass_get_info(anvil_pass_id_t pass);
anvil_pass_id_t anvil_pass_find(const char *name);
```

`anvil_pass_get_info` returns a built-in pass's entry in the pass table (its ID,
name such as `"gvn"`, description and minimum level), NULL for an ID that names
no built-in pass. `anvil_pass_find` returns the built-in pass of that name, or
`ANVIL_PASS_CUSTOM` when there is none; a front end maps a command-line pass name
to the ID `anvil_pass_manager_disable` takes.

### anvil_pass_manager_run_module

```c
anvil_pass_result_t anvil_pass_manager_run_module(anvil_pass_manager_t *pm,
                                                   anvil_module_t *mod);
```

Runs all enabled passes on a module.

**Returns:** `ANVIL_PASS_RUN_UNCHANGED`, `ANVIL_PASS_RUN_CHANGED`, or
`ANVIL_PASS_RUN_ERROR`. The context contains the diagnostic on error.

### anvil_pass_manager_run_func

```c
anvil_pass_result_t anvil_pass_manager_run_func(anvil_pass_manager_t *pm,
                                                 anvil_func_t *func);
```

Runs all enabled passes on a function.

**Returns:** `ANVIL_PASS_RUN_UNCHANGED`, `ANVIL_PASS_RUN_CHANGED`, or
`ANVIL_PASS_RUN_ERROR`. The function is verified before the first pass, then
after every custom pass and after every built-in pass that reports
`ANVIL_PASS_RUN_CHANGED`.

### Built-in Pass Functions

```c
anvil_pass_result_t anvil_pass_const_fold(anvil_func_t *func);
anvil_pass_result_t anvil_pass_dce(anvil_func_t *func);
anvil_pass_result_t anvil_pass_simplify_cfg(anvil_func_t *func);
anvil_pass_result_t anvil_pass_strength_reduce(anvil_func_t *func);
anvil_pass_result_t anvil_pass_copy_prop(anvil_func_t *func);
anvil_pass_result_t anvil_pass_dead_store(anvil_func_t *func);
anvil_pass_result_t anvil_pass_load_elim(anvil_func_t *func);
anvil_pass_result_t anvil_pass_cse(anvil_func_t *func);
```

## Source-Level Debug Information

A front end describes where its code comes from; code generation turns that
into the target's debug information. The IR side is in doc/IR.md ("Source
locations").

### Debug files

```c
unsigned anvil_module_add_debug_file(anvil_module_t *mod, const char *name, const char *directory);
size_t anvil_module_debug_file_count(const anvil_module_t *mod);
bool anvil_module_debug_file(const anvil_module_t *mod, unsigned file, const char **name, const char **directory);
```

`anvil_module_add_debug_file` adds a source file to the module's table and
returns its number, from 1; adding the same name and directory again returns
the same number. `directory` (NULL or empty: none) is where a relative name is
found. It returns 0 for a missing or empty name and when memory runs out, in
which case the table is unchanged. `anvil_module_debug_file` gives a file's
name and directory (NULL when it has none). File 1 is the unit's primary
source file and its directory the compilation directory: a front end adds it
first.

### Locations

```c
typedef struct anvil_debug_loc {
    unsigned file;   /* 0: no location */
    unsigned line;   /* from 1; 0: not known */
    unsigned column; /* from 1; 0: not known */
} anvil_debug_loc_t;

void anvil_set_debug_loc(anvil_ctx_t *ctx, unsigned file, unsigned line, unsigned column);
void anvil_clear_debug_loc(anvil_ctx_t *ctx);
anvil_debug_loc_t anvil_get_debug_loc(const anvil_ctx_t *ctx);
anvil_debug_loc_t anvil_instr_get_debug_loc(const anvil_instr_t *instr);
anvil_debug_loc_t anvil_value_get_debug_loc(const anvil_value_t *value);
anvil_error_t anvil_func_set_debug_loc(anvil_func_t *func, unsigned file, unsigned line, unsigned column);
anvil_debug_loc_t anvil_func_get_debug_loc(const anvil_func_t *func);
```

The builder has a current location: every instruction built after
`anvil_set_debug_loc` takes it, until the next call or
`anvil_clear_debug_loc` (a file of 0 also clears it). The location is not
checked when it is set: the verifier rejects an instruction whose file the
module does not hold. The optimizer's passes and code generation ignore the
builder's location while they run (they give what they create the location of
the instruction it comes from) and leave it as they found it; a custom pass
the pass manager runs starts with none.
`anvil_value_get_debug_loc` gives the location of the instruction defining a
value, and no location for any other value. `anvil_func_set_debug_loc` places
a function's declaration; it fails with `ANVIL_ERR_INVALID_ARG` for a file the
function's module does not hold.

```c
unsigned file = anvil_module_add_debug_file(mod, "sum.c", "/home/me/src");
anvil_func_set_debug_loc(func, file, 3, 1);
anvil_set_insert_point(ctx, anvil_func_get_entry(func));
anvil_set_debug_loc(ctx, file, 4, 12);
anvil_value_t *sum = anvil_build_add(ctx, a, b, "sum"); /* line 4, column 12 */
anvil_set_debug_loc(ctx, file, 5, 5);
anvil_build_ret(ctx, sum);                              /* line 5 */
anvil_clear_debug_loc(ctx);
```

### Debug types and variables

```c
anvil_error_t anvil_module_set_debug_language(anvil_module_t *mod, anvil_debug_language_t language);
anvil_error_t anvil_module_set_debug_producer(anvil_module_t *mod, const char *producer);

anvil_debug_type_t *anvil_debug_type_base(anvil_module_t *mod, const char *name, size_t size_bytes, anvil_debug_encoding_t encoding);
anvil_error_t anvil_debug_type_set_decimal(anvil_debug_type_t *type, unsigned digits, int scale, anvil_debug_decimal_sign_t sign);
anvil_debug_type_t *anvil_debug_type_pointer(anvil_module_t *mod, anvil_debug_type_t *pointee);
anvil_debug_type_t *anvil_debug_type_struct(anvil_module_t *mod, const char *name, size_t size_bytes, bool is_union);
anvil_error_t anvil_debug_type_set_size(anvil_debug_type_t *aggregate, size_t size_bytes);
anvil_error_t anvil_debug_type_add_member(anvil_debug_type_t *aggregate, const char *name, anvil_debug_type_t *type, size_t offset_bytes,
                                          unsigned bit_size, unsigned bit_offset);
anvil_debug_type_t *anvil_debug_type_array(anvil_module_t *mod, anvil_debug_type_t *element, size_t count);
anvil_debug_type_t *anvil_debug_type_function(anvil_module_t *mod, anvil_debug_type_t *result, anvil_debug_type_t *const *params,
                                              size_t num_params, bool variadic, bool prototyped);
anvil_debug_type_t *anvil_debug_type_typedef(anvil_module_t *mod, const char *name, anvil_debug_type_t *type);
anvil_debug_type_t *anvil_debug_type_qualified(anvil_module_t *mod, anvil_debug_type_t *type, anvil_debug_qualifier_t qualifier);
anvil_debug_type_t *anvil_debug_type_enum(anvil_module_t *mod, const char *name, size_t size_bytes, bool is_signed);
anvil_error_t anvil_debug_type_add_enumerator(anvil_debug_type_t *enumeration, const char *name, int64_t value);

anvil_error_t anvil_func_set_debug_type(anvil_func_t *func, anvil_debug_type_t *type);
anvil_error_t anvil_debug_declare_variable(anvil_value_t *alloca, const char *name, anvil_debug_type_t *type, unsigned file, unsigned line,
                                           unsigned arg_no);
anvil_error_t anvil_debug_declare_global(anvil_value_t *global, const char *name, anvil_debug_type_t *type, unsigned file, unsigned line);
```

Debug types describe how a debugger shows a value; they are separate from the
IR types and change no code. A module owns them, and a type is used only in
its module. Every constructor returns NULL for a bad argument or when memory
runs out; the setters return `ANVIL_ERR_INVALID_ARG` or `ANVIL_ERR_NOMEM` and
leave the type unchanged. A refused argument sets the context's error
(`ANVIL_ERR_INVALID_ARG`, naming the call), as running out of memory does.

- The language and the producer (NULL: "ANVIL") are the compile unit's.
  The languages (`ANVIL_DEBUG_LANG_*` in `anvil.h`) are the common ones
  DWARF names: C89, C99, C11, C++ and its 2003, 2011 and 2014 revisions,
  Objective-C and Objective-C++, Ada 83 and 95, Fortran 77, 90, 95, 2003 and
  2008, Pascal 83, Modula-2 and 3, COBOL 74 and 85, PL/I, Java, D, Python,
  Go, Rust, Swift, OCaml, Haskell and Julia. `NONE` (the default) names
  none; `OTHER` is a language DWARF has no code for: the unit names none,
  and the front end names the language in its producer
  (`anvil_module_set_debug_producer`). A unit of DWARF 4 (Mach-O, COFF)
  names a language DWARF 5 added by its predecessor (C11 as C99, the C++
  revisions as C++, Fortran 2003 and 2008 as Fortran 95), or none.
- A base type has a name, a size and an encoding: signed, unsigned, signed
  and unsigned character, boolean, binary floating point, complex (two binary
  floating-point parts of half the size, which is even), and the decimal encodings: packed
  decimal and numeric string (one character a digit), which take their digit
  count, scale (digits after the point; negative: zeros before it) and sign
  through `anvil_debug_type_set_decimal` (at most the digits the size holds
  besides a separate sign). A numeric string's sign is none, over its first
  or last digit (overpunch), or a character before or after the digits
  (separate), as COBOL's `SIGN LEADING` and `SIGN TRAILING`, with or without
  `SEPARATE`, place it; a packed decimal's is the half byte after its
  digits (`TRAILING_SEPARATE`), or none for an unsigned one. The sign values
  start at 2, so a `bool` passed for one is rejected. Until then a
  packed decimal holds two digits a byte but the sign's half byte and is
  signed, a numeric string a digit a byte and is unsigned, both of scale 0.
- A structure or union has a size and members (NULL name: anonymous), each at
  a byte offset, a bit-field when `bit_size` is not 0, its first bit
  `bit_offset` bits past the member's offset in the target's bit order. One of
  size 0 without members is incomplete; one declared before its definition
  takes its size through `anvil_debug_type_set_size` and its members once
  defined, and code generation shows it as it is then.
- Pointers take the target's size (NULL pointee: to nothing in particular);
  arrays an element and a count (0: unknown); function types a result (NULL:
  none), parameters, whether they are variadic and whether the type is
  prototyped (C's `int f()` is not; a variadic one must be); typedefs a name; a
  qualified type const or volatile; an enumeration a size (1 to 8 bytes), a
  signedness (its values read as signed or unsigned numbers of that size) and
  its enumerators.

`anvil_func_set_debug_type` gives a function its source type (a function type
of the module): its result and parameters' types. Variables:

- `anvil_debug_declare_variable` declares a source variable living in the
  memory an ALLOCA of a function of the module points to, at a file and line
  of the module (file 0: not known, and the line is then ignored); `arg_no` from 1 says which parameter it holds
  (parameters are listed in that order), 0 makes it a local. Code generation
  locates it in the ALLOCA's frame slot when the slot exists; a variable whose
  memory the optimizer removed or promoted to registers, or that the printer
  cannot address from a frame register, is shown without a value.
- `anvil_debug_declare_global` declares one living in a global variable of
  the module that the module defines (a declared-only global gets no entry).

```c
anvil_module_set_debug_language(mod, ANVIL_DEBUG_LANG_C11);
anvil_debug_type_t *int_type = anvil_debug_type_base(mod, "int", 4, ANVIL_DEBUG_ENCODING_SIGNED);
anvil_debug_type_t *params[] = { int_type, int_type };
anvil_func_set_debug_type(func, anvil_debug_type_function(mod, int_type, params, 2, false, true));
anvil_value_t *slot = anvil_build_alloca(ctx, i32, "a.addr");
anvil_build_store(ctx, anvil_func_get_param(func, 0), slot);
anvil_debug_declare_variable(slot, "a", int_type, file, 3, 1);
```

## Debug/Dump API

Functions for inspecting IR structures. Useful for debugging and understanding generated IR.
The debug API is automatically included via `anvil.h` (through `anvil_debug.h`).

### anvil_print_module

```c
void anvil_print_module(anvil_module_t *mod);
```

Prints module IR to stdout in human-readable format.

### anvil_print_func

```c
void anvil_print_func(anvil_func_t *func);
```

Prints function IR to stdout.

### anvil_print_instr

```c
void anvil_print_instr(anvil_instr_t *instr);
```

Prints a single instruction to stdout.

### anvil_dump_module

```c
void anvil_dump_module(FILE *out, anvil_module_t *mod);
```

Dumps module IR to specified FILE stream.

**Parameters:**
- `out`: Output FILE stream (e.g., `stderr`, `stdout`, or file handle)
- `mod`: Module to dump

### anvil_dump_func

```c
void anvil_dump_func(FILE *out, anvil_func_t *func);
```

Dumps function IR to specified FILE stream.

### anvil_dump_block

```c
void anvil_dump_block(FILE *out, anvil_block_t *block);
```

Dumps basic block IR to specified FILE stream.

### anvil_dump_instr

```c
void anvil_dump_instr(FILE *out, anvil_instr_t *instr);
```

Dumps instruction to specified FILE stream.

### anvil_dump_value

```c
void anvil_dump_value(FILE *out, anvil_value_t *val);
```

Dumps value reference to specified FILE stream.

### anvil_dump_type

```c
void anvil_dump_type(FILE *out, anvil_type_t *type);
```

Dumps type to specified FILE stream.

### anvil_ctx_set_mir_dump

```c
void anvil_ctx_set_mir_dump(anvil_ctx_t *ctx, FILE *out);
```

After register allocation, writes each function's MachineIR to `out` during
code generation: its blocks and instructions, each value followed by where
the allocator put it (`%7:r3` a register by the target's number, `%7:s1` a
spill slot; a `VECTOR` or `SCALAR` instruction followed by its IR
operation and, for a lane conversion, `widen_low`, `widen_high` or
`narrow`); a conditional branch with a known probability ends with it
(`probability 0.9995`, of its first target). During code generation a line
`; scheduled after allocation` precedes the function's `mir` line when the
scheduling after allocation (doc/BACKENDS.md, "Scheduling after
allocation") gave it a new order. `NULL` turns it off. The same text,
without that line, comes from
`anvil_mir_dump_func(FILE *, const anvil_mir_func_t *)` (`anvil_machine.h`)
for a function built through the MachineIR API. `bench/ir`'s generator
prints it with `--mir`.

### anvil_module_to_string

```c
char *anvil_module_to_string(anvil_module_t *mod);
```

Converts module IR to a newly allocated string.

**Returns:** Allocated string (caller must free), or NULL on failure.

### anvil_func_to_string

```c
char *anvil_func_to_string(anvil_func_t *func);
```

Converts function IR to a newly allocated string.

**Returns:** Allocated string (caller must free), or NULL on failure.

### Example Usage

```c
#include <anvil/anvil.h>

// Print IR to stdout
anvil_print_module(mod);

// Dump to stderr for debugging
anvil_dump_func(stderr, func);

// Save IR to file
FILE *f = fopen("ir_dump.txt", "w");
anvil_dump_module(f, mod);
fclose(f);

// Get IR as string
char *ir = anvil_module_to_string(mod);
printf("IR: %s\n", ir);
free(ir);
```

## Structures

### anvil_arch_info_t

```c
typedef struct {
    anvil_arch_t arch;
    const char *name;
    int ptr_size;           // Pointer size in bytes
    int addr_bits;          // Address bits (24, 31, 32, 64)
    int word_size;          // Native word size in bytes
    int num_gpr;            // Number of general purpose registers
    int num_fpr;            // Number of floating point registers
    anvil_endian_t endian;  // ANVIL_ENDIAN_LITTLE or ANVIL_ENDIAN_BIG
    anvil_stack_dir_t stack_dir; // ANVIL_STACK_DOWN or ANVIL_STACK_UP
    anvil_fp_format_t fp_format; // Floating-point format
    anvil_abi_t abi;        // OS ABI / platform variant
    bool has_condition_codes;
    bool has_delay_slots;
    unsigned fp_formats;    // ANVIL_FP_FORMAT_BIT of each format offered
    anvil_cpu_features_t ieee_features;        // CPU features the IEEE formats need
    anvil_cpu_features_t exact_float_features; // CPU features under which floating loads, stores and copies keep every bit pattern
    anvil_cpu_features_t inexact_float_features; // CPU features under which they do not (m68k's FPU)
    uint8_t aligned_access_bytes; // Scalar accesses wider than a byte only at a multiple of the smaller of their size and this (0: anywhere),
    anvil_cpu_features_t misaligned_access_features; // unless the CPU has these features
    // ... address and loop forms, syntax, data layout and convention rules (doc/BACKENDS.md, "Architecture Information")
} anvil_arch_info_t;
```

`stack_dir`, `fp_format`, `abi` and `syntax` describe the architecture under
its default ABI; another ABI may differ (z/Architecture under
`ANVIL_ABI_SYSV`, the Linux s390x form, grows its stack down, uses IEEE 754 and
prints for the GNU assembler). The context's own format is
`anvil_ctx_get_fp_format`, its ABI `anvil_ctx_get_abi`; no getter gives the
stack direction or the syntax under the context's ABI (doc/REVIEW.md R110).

`num_gpr` and `num_fpr` are the architecture's; passes weigh register pressure
against the CPU's counts, the backend's `register_count` hook where it has one.
The struct shown is abridged (`include/anvil/anvil.h` holds the address,
loop and layout fields, doc/BACKENDS.md "Architecture Information").
`anvil_ctx_get_arch_info(ctx)` answers for the context's CPU: the scaled
indexes a CPU feature adds (`index_scale_features`) are in its
`index_scales`, and a CPU with every feature of `misaligned_access_features`
clears `aligned_access_bytes` (m68k: the 68020 and later, and ColdFire, take
misaligned accesses; ppc64le from POWER8), while `anvil_arch_get_info(arch)` gives the architecture's
row; `anvil_arch_index_scale_folds(info, features, scale)` tells whether
base + index * `scale` folds into an access for a feature set.  The context
keeps that answer and recomputes it when its target or CPU changes; a pointer
it returned is valid until then.  The MachineIR address hooks read the same
rule with the function's CPU features, which the lowering takes from the
context.

### anvil_backend_ops_t

```c
typedef struct anvil_backend_ops {
    const char *name;
    anvil_arch_t arch;

    anvil_error_t (*init)(anvil_backend_t *be, anvil_ctx_t *ctx);
    void (*cleanup)(anvil_backend_t *be);
    void (*reset)(anvil_backend_t *be);
    anvil_error_t (*prepare_ir)(anvil_backend_t *be, anvil_module_t *mod);
    anvil_error_t (*codegen_module)(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len);
    anvil_error_t (*codegen_func)(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len);
    const anvil_arch_info_t *(*get_arch_info)(anvil_backend_t *be);
    void *priv;

    anvil_error_t (*classify_abi_value)(anvil_backend_t *be, anvil_type_t *type, bool is_return, anvil_abi_value_plan_t *plan);
    anvil_value_t *(*build_va_arg)(anvil_backend_t *be, anvil_value_t *cursor_storage, anvil_type_t *type, const char *name);
    bool (*atomic_is_lock_free)(anvil_backend_t *be, anvil_type_t *type);
    unsigned (*vector_operation_cost)(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
    size_t (*preferred_vector_bytes)(anvil_backend_t *be, anvil_type_t *element);
    size_t (*widest_vector_bytes)(anvil_backend_t *be, anvil_type_t *element); // optional
    // ...
    unsigned (*register_count)(anvil_backend_t *be, anvil_register_file_t file); // optional
    anvil_cpu_model_t (*default_cpu)(anvil_backend_t *be); // optional
    anvil_mem_lowering_t (*mem_lowering)(anvil_backend_t *be, const anvil_mem_request_t *request); // optional
    anvil_decimal_lowering_t (*decimal_lowering)(anvil_backend_t *be, const anvil_decimal_request_t *request); // required
    unsigned (*division_cost)(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type); // optional
    size_t (*aggregate_register_parts)(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return,
                                       anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS]); // optional
} anvil_backend_ops_t;
```

`anvil_register_backend` requires `name`, `codegen_module` and
`decimal_lowering`; a NULL hook means what its row says.

**Fields:**
| Field | Description |
|-------|-------------|
| `name` | Human-readable backend name |
| `arch` | Architecture enum value |
| `init` | Initialize backend state (NULL: nothing to initialize) |
| `cleanup` | Free all backend resources |
| `reset` | Clear cached pointers to IR values (prevents dangling pointers) |
| `prepare_ir` | Optional: lower/legalize/transform IR before codegen (NULL to skip) |
| `codegen_module` | Generate assembly for entire module |
| `codegen_func` | Generate assembly for single function |
| `get_arch_info` | Return architecture information (`anvil_backend_arch_info`: the core table's entry) |
| `widest_vector_bytes` | Optional: the widest vector of a lane type the CPU runs, which a width limit the user sets may reach past the tuning (NULL: `preferred_vector_bytes`) |
| `aggregate_register_parts` | Optional: the parts (`anvil_abi_part_t`: offset, size, floating or general register; at most `ANVIL_ABI_MAX_PARTS`, in order, covering the object) in which a BYVAL argument or SRET result of `type` under convention `cc` moves between memory and registers, each one load or store; 0 when the ABI moves it another way. Code generation preparation then copies such aggregates part by part at calls and function boundaries (doc/OPTIMIZATION.md, "Codegen Preparation") |
| `priv` | Private backend data |
| `classify_abi_value` | How the ABI passes or returns a `type` other than an integer, floating-point or pointer one (`anvil_abi_value_plan_t`: registers, memory, pieces; NULL: refused) |
| `build_va_arg` | The next variadic argument of `type` from the cursor at `cursor_storage` (NULL: `va_arg` is refused) |
| `atomic_is_lock_free` | Whether atomic operations on `type` need no lock on the current CPU (NULL: never) |
| `vector_operation_cost` | The price of `operation` on `type` in `shape` (lanes, scalar, widening sums) on the current CPU; 0: not available. Read by the vectorizer, strength reduction and contraction |
| `preferred_vector_bytes` | The widest vector of a lane type the vectorizers form on the CPU (NULL or 0: none); see `anvil_vector_preferred_bytes` |
| `build_va_copy` | A copy of a variadic cursor (`va_copy`) as a value |
| `build_va_copy_into` | The same, stored into `destination` |
| `param_attr_support` | Bit mask of `(1u << anvil_param_attr_t)` values the target lowers |
| `abi_support` | Bit mask of `(1u << anvil_abi_t)` values the target implements (0: no check) |
| `reloc_model_supported` | Whether the target produces a relocation model for the current ABI (STATIC always) |
| `default_reloc_model` | The model DEFAULT means (NULL: STATIC) |
| `local_call_convention` | The convention an internal function called only directly may take (NULL or `ANVIL_CC_DEFAULT`: none) |
| `sibling_calls` | Whether, under the current ABI, a call whose result the function returns may release the frame and jump to the callee (NULL: never; doc/BACKENDS.md, "Sibling Calls") |
| `indexed_displacement` | Whether base + scaled index + displacement is one load or store on the current CPU (NULL: no such form) |
| `shift_subtract_multiplies` | Whether `x * (2^k - 1)` runs sooner as `(x << k) - x` on the current CPU (NULL: never) |
| `select_spreads_constant_adds` | Whether `x + (c ? k1 : k2)` costs no more as `c ? x + k1 : x + k2` (NULL: never) |
| `select_branchless` | Whether, on the current CPU, the code generator prints the select a query describes without a branch (a conditional move or select), the rule its printer applies: a capability, no price (NULL: every integer and FP select is branchless; `ANVIL_SELECT_OTHER` never is) |
| `compare_immediate` | Whether a compare of `bits`-wide integers holds `value` in the instruction (NULL: never) |
| `operation_immediate` | Whether, on the current CPU, an add, sub, mul, and, or or xor of two `bits`-wide integers takes `value` as its second operand without building it in a register (NULL: never) |
| `max_stack_alignment` | The largest alignment of a stack object for the current ABI (NULL: the types' natural ones) |
| `max_global_alignment` | The largest alignment of a global object the object format places (NULL: the types' natural ones) |
| `register_count` | How many general (or vector) registers the current CPU gives code to work in, for passes weighing register pressure (NULL: `num_gpr`/`num_fpr`) |
| `default_cpu` | The CPU model the current ABI's platform assumes when the client names none (NULL or `ANVIL_CPU_GENERIC`: `anvil_arch_default_cpu`) |
| `mem_lowering` | Optional: how a block memory operation is performed: the shared expansion, the module's routine, or natively by the backend (NULL: `anvil_mem_default_lowering`; doc/IR.md, "Block Memory Operations") |
| `decimal_lowering` | Required: how a decimal operation that the integer expansion takes (a sum, difference, move or comparison of packed fields of 8 bytes at most, doc/BACKENDS.md "Decimal arithmetic") is performed: `ANVIL_DECIMAL_LOWER_INTEGERS`, loads, integer arithmetic and stores from `ANVIL_OPT_BASIC`, or `ANVIL_DECIMAL_LOWER_CALL`, the call the backend lowers as it does every other decimal call. The request (`anvil_decimal_request_t`) names the routine (`anvil_decimal_routine_t`) and its `count` operands (`anvil_decimal_operand_t`: precision, scale, encoding, signedness; the receiver first) |
| `division_cost` | The price of one integer division or remainder at most a register wide, on the scale of `vector_operation_cost`'s scalar rows (NULL or 0: not known); a wider one, a run-time routine, takes a fixed price |

**Note:** The `reset` function is called by `anvil_ctx_destroy()` before destroying modules. This ensures that any cached pointers to `anvil_value_t` in backend data structures (like stack slots or string tables) are cleared before the IR values are freed.

### Decimal lowering types

The types of the `decimal_lowering` hook, in `include/anvil/anvil.h`:

```c
typedef enum {
    ANVIL_DECIMAL_ADD, ANVIL_DECIMAL_SUB, ANVIL_DECIMAL_MUL, ANVIL_DECIMAL_DIV,
    ANVIL_DECIMAL_MOVE, ANVIL_DECIMAL_COMPARE, ANVIL_DECIMAL_TO_INT, ANVIL_DECIMAL_FROM_INT,
    ANVIL_DECIMAL_ROUTINES
} anvil_decimal_routine_t;

typedef struct {
    unsigned precision;
    unsigned scale;
    anvil_decimal_encoding_t encoding;
    bool is_signed;
} anvil_decimal_operand_t;

typedef enum { ANVIL_DECIMAL_LOWER_CALL, ANVIL_DECIMAL_LOWER_INTEGERS } anvil_decimal_lowering_t;

enum { ANVIL_DECIMAL_MAX_OPERANDS = 3 };

typedef struct {
    anvil_decimal_routine_t routine;
    unsigned count;
    anvil_decimal_operand_t operands[ANVIL_DECIMAL_MAX_OPERANDS];
} anvil_decimal_request_t;
```

| Type | Description |
|------|-------------|
| `anvil_decimal_routine_t` | The decimal operations (`anvil_build_decimal_*`), each a call of its run-time routine (`__anvil_decimal_add` ...; doc/IR.md, "Decimal Arithmetic"); `ANVIL_DECIMAL_ROUTINES` counts them |
| `anvil_decimal_operand_t` | An operand's decimal type: its digits, the digits after the point, the encoding (packed, IBM zoned, ASCII zoned) and whether it is signed |
| `anvil_decimal_lowering_t` | The hook's answer: `ANVIL_DECIMAL_LOWER_CALL` leaves the call (the run-time routine, or the backend's own decimal instructions in its place); `ANVIL_DECIMAL_LOWER_INTEGERS` expands it into loads of the operands, integer arithmetic on their digits and stores of the receiver |
| `ANVIL_DECIMAL_MAX_OPERANDS` | The most operands an operation has: a receiver and two operands |
| `anvil_decimal_request_t` | The operation the hook decides: its routine and its `count` operands in the routine's order (the receiver first for the arithmetic and a move) |
