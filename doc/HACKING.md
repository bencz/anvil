# ANVIL Hacking Guide

This guide is for developers who want to contribute to ANVIL or understand its internals.

## Getting Started

### Prerequisites

- C compiler (GCC or Clang)
- Make
- Basic understanding of compiler design
- Familiarity with at least one target architecture

### Building

```bash
# Clone and build (builds the static lib + simple examples)
git clone <repository>
cd anvil
make                 # == make lib examples

# Just the library
make lib             # produces lib/libanvil.a

# Build and run the regression test suite
make tests

# Runtime examples: generate asm, assemble/link, and execute it
make examples-runtime
make test-examples

# Advanced examples (fp_math_lib, dynamic_array, base64_lib)
make examples-advanced
make test-examples-advanced

# Clean build
make clean && make
```

**Build flags:** `CFLAGS` in the `Makefile` is

```make
CFLAGS = -Wall -Wextra -std=c11 -D_GNU_SOURCE -I./include -g -O2
```

The `-D_GNU_SOURCE` define is **required**: ANVIL compiles with `-std=c11`, under
which `strdup` (and a few other POSIX functions) are not declared by default. If you
add a custom build invocation or a separate compile step, keep `-D_GNU_SOURCE` or you
will get implicit-declaration warnings/errors for `strdup`.

**Make targets:**

| Target | Description |
|--------|-------------|
| `all` | `lib` + `examples` (default) |
| `lib` | Build `lib/libanvil.a` |
| `examples` | Build the simple example programs under `build/examples/` |
| `tests` | Build and run the regression tests (see Testing) |
| `examples-runtime` / `test-examples` | Build/run the executable examples in `examples/basic_runtime` |
| `examples-advanced` / `test-examples-advanced` | Build/run `fp_math_lib`, `dynamic_array`, `base64_lib` |
| `install` | Install headers + lib to `/usr/local` |
| `clean` | Remove `build/` and `lib/` |

### Project Structure

```
anvil/
├── include/anvil/
│   ├── anvil.h              # Public API
│   ├── anvil_internal.h     # Internal structures; integer width helpers (anvil_opt_width_mask, anvil_opt_sign_bit, anvil_opt_sign_extend, anvil_opt_extend, anvil_opt_int_limits); compare predicates (anvil_op_is_*compare)
│   ├── anvil_cpu.h          # CPU models + feature flags
│   ├── anvil_debug.h        # IR dump/print API
│   ├── anvil_opt.h          # Optimization API
│   ├── anvil_machine.h      # MachineIR + register allocation API
│   ├── anvil_arm64_mir.h    # ARM64 MIR lower/verify/regalloc/emit entry points
│   ├── anvil_x86_64_mir.h   # x86-64 MIR entry points
│   ├── anvil_x86_mir.h      # x86 MIR entry points
│   ├── anvil_ppc_mir.h      # Shared PPC MIR entry points
│   ├── anvil_m68k_mir.h     # m68k MIR entry points
│   └── anvil_mainframe_mir.h# Shared mainframe MIR entry points
├── src/
│   ├── core/                # Core library
│   │   ├── context.c        # Context management
│   │   ├── cpu_table.c      # CPU model/feature table
│   │   ├── types.c          # Type system
│   │   ├── module.c         # Module management
│   │   ├── function.c       # Function management
│   │   ├── value.c          # Values and instructions
│   │   ├── builder.c        # IR builder
│   │   ├── strbuf.c         # String buffer
│   │   ├── backend.c        # Backend registry
│   │   ├── ir_dump.c        # IR dump/print
│   │   └── verify.c         # Source-IR verifier
│   ├── machine/             # Target-independent MachineIR infrastructure
│   │   ├── machine_ir.c     # MachineIR builder/queries
│   │   └── regalloc.c       # Linear-scan register allocation + spilling
│   ├── opt/                 # IR optimization passes
│   └── backend/             # Target backends
│       ├── common/                   # Shared target-independent backend utilities
│       │   ├── lower_map.c, lower_map.h # What each lowering made of IR values and blocks
│       │   ├── ir_lower.c, ir_lower.h   # Shared IR-to-MIR lowering state, values, addresses, control flow
│       │   ├── ir_lower_instr.c         # Shared lowering driver and target-independent instructions
│       │   ├── ir_lower_pair.c          # SELECT and 64-bit word pairs on 32-bit targets
│       │   ├── ir_lower_bits.c          # Bit counts and byte swaps: priced forms, generic sequences, reversed accesses
│       │   ├── ir_lower_soft_float.c    # Floating point through run-time routines on CPUs without an FPU
│       │   ├── decimal_mir.c, decimal_mir.h # Decimal operations a target's instructions take
│       │   ├── gnu_data.c, gnu_data.h # GAS data emission with symbol callback
│       │   ├── dwarf.c, dwarf.h, dwarf_abbrev.h # Debug information directives of the GNU-syntax printers and their abbreviation table
│       │   └── asm_addend.c, asm_addend.h # Symbol addend text of every printer, GAS and HLASM
│       ├── x86/                      # x86 family (32-bit and 64-bit)
│       │   ├── x86_32_lower.c, x86_64_lower.c
│       │   ├── x86_32_legal.c, x86_64_legal.c
│       │   ├── x86_32_codegen.c, x86_64_codegen.c
│       │   ├── x86_32_helpers.c
│       │   ├── x86_32_internal.h, x86_64_internal.h
│       │   ├── targets/              # Target identity and vtables
│       │   ├── abi/                  # Calling conventions and varargs
│       │   └── asm/                  # GAS emission per execution mode
│       ├── systemz/                  # S/370 lineage, distinct ISA descriptors
│       │   ├── systemz_lower.c, systemz_legal.c, systemz_codegen.c
│       │   ├── systemz_target.c, systemz_internal.h
│       │   ├── targets/              # S/370, XA, S/390, z/Architecture
│       │   ├── abi/                  # MVS-oriented arena linkage; Linux s390x ELF
│       │   └── asm/                  # HLASM instructions/data/symbols; the GNU as syntax
│       ├── ppc/                      # PowerPC family
│       │   ├── ppc_lower.c, ppc_legal.c, ppc_emit.c, ppc_codegen.c, ppc_decimal.c
│       │   ├── ppc_target.c, ppc_internal.h
│       │   ├── targets/              # PPC32, PPC64 BE, PPC64 LE
│       │   └── abi/                  # ELF32, ELFv1, ELFv2
│       ├── arm64/                     # Reference MachineIR backend
│       │   ├── arm64.c               #   thin backend_ops driver
│       │   ├── arm64_mir.c           #   source IR -> MachineIR -> asm
│       │   ├── arm64_helpers.c
│       │   ├── arm64_internal.h
│       │   └── opt/                  # ARM64-specific peephole/branch passes
│       └── m68k/                     # Motorola 68000 family and ColdFire
│           ├── m68k_lower.c, m68k_legal.c, m68k_codegen.c, m68k_scalar.c
│           ├── m68k_internal.h
│           ├── abi/                  # Linux m68k SysV convention and varargs
│           └── asm/                  # GAS printer (Motorola syntax)
├── tests/                   # Regression tests (see Testing)
│   └── upstream/            # Reproducers of other compilers' defects, run by hand (each names its command)
├── examples/                # Example programs
├── doc/                     # Documentation
├── Makefile
└── README.md
```

## Code Style

### Naming Conventions

```c
// Public API: anvil_ prefix, snake_case
anvil_ctx_t *anvil_ctx_create(void);
anvil_error_t anvil_module_codegen(...);

// Internal functions: module prefix, snake_case
static void s370_emit_prologue(...);
static anvil_error_t x86_codegen_module(...);

// Types: anvil_ prefix, _t suffix
typedef struct anvil_ctx anvil_ctx_t;
typedef enum anvil_arch anvil_arch_t;

// Constants: ANVIL_ prefix, UPPER_CASE
#define ANVIL_OK 0
#define ANVIL_ERR_NOMEM 1

// Local variables: snake_case
int label_counter;
anvil_func_t *current_func;
```

### Formatting

- 4-space indentation (no tabs)
- Opening brace on same line
- Space after keywords (if, for, while)
- No space after function names
- 80-100 character line limit

```c
// Good
if (condition) {
    do_something();
}

for (int i = 0; i < count; i++) {
    process(items[i]);
}

// Bad
if(condition){
    do_something();
}
```

### Comments

```c
// Single-line comments for brief notes

/* Multi-line comments for
 * longer explanations */

/**
 * Function documentation
 * @param ctx Context
 * @return Error code
 */
anvil_error_t anvil_func(anvil_ctx_t *ctx);
```

## Core Components

### Adding a New IR Operation

1. Add the operation to `anvil_op_t` in `anvil.h`, before `ANVIL_OP_COUNT`:

```c
typedef enum {
    // ...existing ops...
    ANVIL_OP_NEW_OP,
    ANVIL_OP_COUNT
} anvil_op_t;
```

2. Describe it in `src/core/op_info.c`: its dump name, its flags (`ANVIL_OPF_RESULT` when it defines a value, `PURE`,
   `COMMUTATIVE`, `TRAPS`, `MEMORY`, `FP_ENV`, `TERMINATOR`, `LANES` when the shared lowering gives it a lane-wise vector
   form, `COUNT` when its second operand is a shift amount of any integer width) and its operand counts (`FIXED(n)`,
   `AT_LEAST(n)` or `RANGE(least, most)`). The verifier checks the operand count, the result's presence and every
   operand's owner from this entry before the operation's own rules; CSE and the vector lowering read the counts too.

```c
    [ANVIL_OP_NEW_OP] = {"new_op", ANVIL_OPF_PURE | ANVIL_OPF_RESULT, FIXED(1)},
```

3. Write its type rule once, as an `anvil_sem_*` predicate in `src/core/types.c`, and call it from the operation's case
   in `verify_instr` (`src/core/verify.c`) and from the builder.

4. Declare the builder in `anvil.h` and implement it in `builder.c`, rejecting what the type rule refuses with a
   message in the context, as `build_unop` does:

```c
anvil_value_t *anvil_build_new_op(anvil_ctx_t *ctx, anvil_value_t *val, const char *name)
{
    if (!ctx || !builder_value_is_usable(ctx, val) || !anvil_sem_new_op_types(val->type)) {
        if (ctx)
            builder_invalid(ctx, "new_op needs ...");
        return NULL;
    }
    anvil_instr_t *instr = anvil_instr_create(ctx, ANVIL_OP_NEW_OP, val->type, name);
    if (!instr)
        return NULL;
    if (!anvil_instr_add_operand(instr, val))
        return builder_discard(ctx, instr);
    return finish_value(ctx, instr);
}
```

5. Lower it to MachineIR in the shared lowering (`src/backend/common/ir_lower.c`) and give it each backend's form
   ([BACKENDS.md](BACKENDS.md)), on every target in the same change.

### Adding a New Type

1. Add to `anvil_type_kind_t` if needed:

```c
typedef enum {
    // ...existing kinds...
    ANVIL_TYPE_NEW_KIND,
} anvil_type_kind_t;
```

2. Add creation function in `types.c`:

```c
anvil_type_t *anvil_type_new_kind(anvil_ctx_t *ctx, /* params */)
{
    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_NEW_KIND);
    if (!type) return NULL;
    
    // Initialize type-specific fields
    type->size = /* calculate size */;
    type->align = /* calculate alignment */;
    
    return type;
}
```

3. Declare in `anvil.h`:

```c
anvil_type_t *anvil_type_new_kind(anvil_ctx_t *ctx, /* params */);
```

### Adding Error Handling

1. Add error code to `anvil_error_t`:

```c
typedef enum {
    ANVIL_OK = 0,
    // ...existing errors...
    ANVIL_ERR_NEW_ERROR,
} anvil_error_t;
```

2. Give it a case in `anvil_error_string` (`src/core/context.c`; its switch has
   no `default`, so `-Wswitch` names a missing one), an entry in
   `tests/context_error_regression.c`'s list of codes, and a line in the code
   lists of doc/API.md and DOCUMENTATION.md.

3. Use consistently:

```c
if (bad_condition) {
    return ANVIL_ERR_NEW_ERROR;
}
```

## Backend Development

### Adding a New Backend (recommended approach)

New backends should lower through **MachineIR**, following the **ARM64 reference
backend** (`src/backend/arm64/`). The x86-64 and x86 modes
(`src/backend/x86/`) backends are concrete, non-RISC examples of the same pattern.
Do not write a monolithic `emit_instr` switch directly over source IR; instead split
the backend into:

| File | Role |
|------|------|
| `<arch>/<arch>.c` | Thin `anvil_backend_ops_t` driver. Implements `init`/`cleanup`/`reset`/`codegen_*` by calling the MIR pipeline below. |
| `<arch>/<arch>_mir.c` | The real work: `anvil_<arch>_lower_func_to_mir`, `anvil_<arch>_verify_mir_legal`, `anvil_<arch>_regalloc_mir`, and `anvil_<arch>_emit_mir[_abi]`. |
| `<arch>/<arch>_internal.h` | Internal structs/descriptor tables shared across the backend's `.c` files. |
| `<arch>/<arch>_helpers.c` | Small shared helpers (register names, descriptor lookup, etc.). |
| `include/anvil/anvil_<arch>_mir.h` | Public-ish entry points for the four pipeline stages (used by regression tests and the driver). |

**The MachineIR pipeline** (see `anvil_<arch>_regalloc_mir` in any reference
backend) runs, per function:

```
anvil_<arch>_lower_func_to_mir(func)      // source IR -> MachineIR (anvil_machine.h)
  -> anvil_<arch>_verify_mir_legal(...)   // reject illegal/un-lowered MIR
  -> anvil_mir_coalesce_copies(...)       // remove redundant COPY chains
  -> anvil_<arch>_verify_mir_legal(...)
  -> anvil_regalloc_linear_scan_classes(mir, configs, n)   // per-class allocation
  -> anvil_mir_materialize_spills(mir, scratch_configs, n) // insert reload/spill code
  -> anvil_<arch>_verify_mir_legal(...)
// then anvil_<arch>_emit_mir[_abi](mir, ...) emits target assembly
```

All of these are declared in `include/anvil/anvil_machine.h`. The driver in
`<arch>.c` simply calls `lower -> regalloc -> emit` and routes the result through
`codegen_func`/`codegen_module`.

**Register-pool / regalloc considerations** (these are the easiest things to get
wrong):

- The **allocatable pools** passed to `anvil_regalloc_linear_scan_classes` must be
  **callee-saved registers only**. The allocator has *no call-clobber model*; it does
  not know a `CALL` destroys caller-saved registers, so any value it places in a
  caller-saved register that is live across a call would be corrupted. Reference
  backends therefore hand the allocator only callee-saved GPR/FPR pools (see the
  `alloc_gpr_regs`/`alloc_fpr_regs` arrays in the per-ABI descriptor tables).
- The **scratch pools** passed to `anvil_mir_materialize_spills` must be **disjoint
  from any fixed-register assignments** (ABI argument/return registers, etc.) and
  **large enough for the worst-case number of simultaneous spill temporaries in a
  single instruction**; otherwise spill materialization runs out of scratch registers.
- The **ABI is expressed as fixed-register vregs plus a descriptor table**: argument,
  return, and clobbered registers are modeled by creating vregs pinned to physical
  registers (`anvil_mir_set_fixed_reg`), and per-ABI facts (which regs are
  allocatable/scratch/fixed, decoration, stack alignment) live in a descriptor table
  selected by `anvil_abi_t` / `anvil_cc_t`. The x86_64 backend selects SysV/Darwin/
  Win64 descriptors this way, and the x86 backend selects cdecl/stdcall/fastcall
  descriptors. The effective convention is immutable in
  `func->type->data.func.cc`; each CALL copies it into `instr->call_cc`, so an
  indirect VTable call cannot inherit the caller's ABI accidentally.

For the full design rationale and instruction-level details, see
[`BACKENDS.md`](BACKENDS.md) and [`ARM64_REFACTOR.md`](ARM64_REFACTOR.md) rather than
duplicating backend internals here.

### Backend Checklist

When implementing a new backend, ensure you handle:

- [ ] All arithmetic operations (add, sub, mul, div, mod, neg)
- [ ] All bitwise operations (and, or, xor, not, shl, shr, sar)
- [ ] All comparison operations (eq, ne, lt, le, gt, ge, unsigned variants)
- [ ] Memory operations (alloca, load, store, gep)
- [ ] Control flow (br, br_cond, call, ret)
- [ ] Type conversions (trunc, zext, sext, bitcast, ptrtoint, inttoptr)
- [ ] PHI nodes and select
- [ ] Function prologue/epilogue
- [ ] Parameter passing
- [ ] Return values
- [ ] Global variables
- [ ] Constants (integers, floats, null, strings)

### Testing

There are four complementary kinds of tests.

**The host.** No suite assumes an x86-64 host. What runs generated code on the
machine builds it for the host's target. One set of conditions on the compiler's
predefined macros names that target, `tests/platform/host_target.h`: an ELF
target is a Linux one (x32, AArch64 ILP32, big-endian AArch64, little-endian
32-bit PowerPC and big-endian ELFv2 PowerPC 64 are none), ARM64 macOS is
`arm64_macos` (no other Apple system, iOS, watchOS and the rest, is one) and
Windows x64 `x86_64_windows`. The C programs include it (`tests/platform/host.h`, `ANVIL_TEST_HOST_ARCH`, which
`samples/smalltalk/tests/host_target.h` also reads); `tests/host_arch.sh`
preprocesses it with the host's C compiler (`cc`, else `gcc` or `clang`), so the
scripts know the same host (`host_arch`, the name of MCC, cobcy and
`bench/ir/run.sh`, and `host_runtime_target`, the runtime generators' of
`tests/target_name.h`); MCC's and cobcy's default `-arch` follow the same
conditions, and `mcc -print-arch` and `cobcy -print-arch` print it (the MCC
driver test and cobcy's corpus compare them on the current host;
`tests/check_host_conditions.py`, run by `make tests`, preprocesses the three
copies with `clang --target=TRIPLE` for every listed host and compares the
header's runtime name, `anvil_arch_t` constant and `ANVIL_TEST_HOST_<target>`
macro too; a triple on which clang fails to preprocess an empty input is
reported as a target clang lacks and skipped, the check fails when it checks
no host, and with no `clang` on the path it prints a skip and `make tests`
passes). `host_native_runtimes` lists the runtime generators' targets the
host runs natively, the host's own and i386 on an x86-64 host, for the
runtime scripts. `host_runs ARCH` succeeds when the host runs ARCH's
programs natively and prints the C compiler's flags for them (the host's target,
and i386 with `-m32` on an x86-64 host, the rule of `run_i386`);
`tests/host_arch.py` gives the Python harnesses the same functions. Without a
relocation flag, MCC's code for the host's target has the relocation model of
the compiler MCC was built with (position independent when it predefines
`__PIE__`) where the backend has that form, so it links with the host's `cc`
and its defaults (the harnesses assume the compiler that builds MCC and the one
that links its code make the same kind of executable, as the distributions'
`cc`, `gcc` and `clang` do). Static ELF code links with `-no-pie`
(`static_link_flags`), which a linker that makes position-independent
executables needs for it (ARM64's page-relative address of `stdout`, i386's
text relocations, s390x's calls to and addresses of a shared library's
symbols): the code of ANVIL's API in the runtime scripts, the examples
(`examples/host.mk`) and cobcy's,
and MCC's where `mcc_link_flags MCC FLAGS` finds it static by asking MCC
(`-print-reloc-model`: `-fno-pic` or `-fno-pie`, another target, as i386 on an
x86-64 host, or a backend without position-independent code, SystemZ and
m68k, R423); `bench/ir` and the MCC bench build their references with
`-fno-pie` where the measured code is static, and link both programs alike
(`tests/run_bench_reloc.sh`, run by `make tests`, checks `bench/ir`'s choice).
Some tests write the same `-no-pie` in their own commands: those that link
ANVIL's static code on a Linux host (`run_x86` in
`tests/platform/posix/host.c`, `call_reloc_core_regression`, the Smalltalk
lowering, dispatch and AOT tests), and `tests/run_qemu.py`, which links every
program, the reference's too, with the target's non-PIE start file
(`crt1.o`) itself. Where the host's compiler makes position-independent
executables, MCC's host code is PIE, so the host target's static form runs
there in a pass of its own: `run_exec_tests.sh --all-opts
--mcc-flags=-fno-pie` (where it does not, `--mcc-flags=-fPIE` runs the PIE
form). The runtime scripts `tests/run_aggregate_abi.sh`,
`run_decimal_runtime.sh` and `run_mem_runtime.sh` run what
`host_native_runtimes` lists with the host's C compiler, and
`run_fcmp_i1_runtime.sh` the host's own target (`host_runtime_target`) only.
The first three run the other targets under qemu-user where it is
installed, and `run_fcmp_i1_runtime.sh` every m68k CPU model through GCC and
qemu-m68k. A check of one target's text assembles it through `anvil_test_host` (`tests/platform/host.h`): with that target's GNU
assembler (`gnu_assemble`, `assemble_i386`: the cross binutils `<triple>-as`, or
the host's `as` when it is that target's), or with Clang's integrated assembler
(`cross_assemble`: `clang --target=TRIPLE`; a Clang built without the target
fails the check); i386 text takes GNU as for i386 where there is one, else
Clang. A check whose assembler is missing, or that runs x86 code on another host
(`run_i386`, `run_x86_64`), prints `[skip]` and the reason; a missing text (its
code generation failed) fails the check, so none passes silently.

**1. MIR-lowering regression tests** (`tests/*_mir_lowering_regression.c`). These are
the primary way to test a MachineIR backend. Each is a standalone program that builds
source IR, drives the backend's MIR pipeline, and asserts on the generated assembly
text (or on MIR-level properties). Existing examples:

```
tests/arm64_mir_lowering_regression.c
tests/x86_64_mir_lowering_regression.c
tests/x86_mir_lowering_regression.c
tests/ppc_mir_lowering_regression.c
tests/mainframe_mir_lowering_regression.c
```

The full test list (also including `core_arm64_regression`, `ir_verifier_regression`,
`optimizer_regression`, and `machine_regalloc_regression`) is wired into the `TESTS`
variable in the `Makefile`. To add a new backend's regression test:

1. Create `tests/<arch>_mir_lowering_regression.c` following the existing files.
2. Add `$(BUILD_DIR)/tests/<arch>_mir_lowering_regression` to the `TESTS` list in the
   `Makefile`. The generic rule `$(BUILD_DIR)/tests/%: tests/%.c $(LIB_PATH)` builds
   and links each test against `lib/libanvil.a`.
3. Run the suite:

```bash
make tests          # builds and runs every test in TESTS, stops on first failure
```

A minimal test skeleton:

```c
#include <anvil/anvil.h>
#include <assert.h>
#include <string.h>

int main(void) {
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_YOUR_ARCH, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "test");

    /* Build: int add(int a, int b) { return a + b; } */
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32, i32 };
    anvil_type_t *fty = anvil_type_func(ctx, i32, params, 2, false);
    anvil_func_t *fn = anvil_func_create(mod, "add", fty, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *r = anvil_build_add(ctx,
        anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1), "r");
    anvil_build_ret(ctx, r);

    char *asm_out = NULL; size_t len = 0;
    assert(anvil_module_codegen(mod, &asm_out, &len) == ANVIL_OK);
    assert(asm_out && strstr(asm_out, "add"));  /* assert on expected instructions */

    free(asm_out);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return 0;
}
```

**2. Execution tests** (`examples/basic_runtime`, via `test-examples`). These generate
assembly, assemble and link it with a C driver, run the result, and check its exit
status/output, so they confirm the emitted code actually *runs* correctly on the
host. Build/run them with:

```bash
make test-examples            # examples/basic_runtime
make test-examples-advanced   # fp_math_lib, dynamic_array, base64_lib
```

**3. Differential fuzzing with csmith** (`tests/fuzz_csmith.py`). Each seed is a
csmith program, kept only when Clang's `-O0` build is clean under AddressSanitizer
and UndefinedBehaviorSanitizer on the host (a seed that traps or runs past the
timeout is skipped, and the report counts why). MCC compiles it at `-O0`, `-Og`,
`-O1`, `-O2` and `-O3` for every configuration, and the exit code and the checksum
it prints are compared with Clang's `-O0` build for the same target:

| Configuration | MCC | Runs |
|---|---|---|
| `x86_64`, `x86_64-haswell`, `x86_64-v4` | `-arch=x86_64`, `-mcpu=haswell`, `-mcpu=x86-64-v4` | on the host (the host CPU must have the features) |
| `i486`, `pentium4` | `-arch=x86 -mcpu=...` | on the host, linked `-m32` |
| `arm64`, `ppc32`, `ppc64`, `ppc64le` | `-arch=...` | under qemu-user, linked as `tests/run_qemu.py` links |
| `ppc64-power9`, `ppc64-power10`, `ppc64le-power9`, `ppc64le-power10` | `-mcpu=power9`, `-mcpu=power10` | under qemu-user with that CPU |
| `s390x`, `m68k`, `riscv64` | none | listed as not run (`tests/run_qemu.py` rows with `mcc=None`): no m68k or RISC-V backend; SystemZ emits HLASM only |

```bash
# Seeds 1 to 500 on every configuration this host can run, 4 seeds at a time.
python3 tests/fuzz_csmith.py run --seeds 1-500 -j 4 --out build/fuzz-csmith \
    --sysroots ~/.local/share/cross-sysroots --csmith-include /usr/include
# Only some configurations and levels; the first 3 distinct failures reduced by cvise.
python3 tests/fuzz_csmith.py run --seeds 1-100 --configs x86_64,arm64 --levels 0,2 --reduce 3
# MCC itself under valgrind's memcheck, or a sanitizer build of MCC (make sanitize).
python3 tests/fuzz_csmith.py run --seeds 1-20 --configs x86_64 --valgrind --mcc-timeout 900
python3 tests/fuzz_csmith.py run --seeds 1-100 --mcc samples/mcc/mcc-sanitize
# One failure of an earlier run reduced; then the levels and passes it depends on.
python3 tests/fuzz_csmith.py reduce 42 arm64 2 --out build/fuzz-csmith
python3 tests/fuzz_csmith.py bisect build/fuzz-csmith/reduce/42_arm64_O2/spec.json build/fuzz-csmith/reduce/42_arm64_O2/case.c
```

`--sysroots DIR` finds each qemu target's C library in `DIR/<arch>/usr/<triple>`
(or `DIR/<arch>`), and `--sysroot ARCH=DIR` names one; a configuration without its
sysroot, its qemu or its host CPU features is reported as not run. The csmith
runtime headers (`csmith.h`, in Fedora's `csmith-devel`) are found with
`--csmith-include`. `--csmith-options` replaces the default generator options:
programs about a tenth of csmith's default size, so that more seeds run per hour
(bit-fields and packed structs, csmith's `#pragma pack(1)`, included). The report
(`report.txt`, `report.json` in `--out`) lists, per configuration and level, how
many programs matched Clang, then every failure and the distinct failure signatures;
it depends only on the seeds, the options and the tools, not on `-j`, but for
programs near a time limit (`--mcc-timeout`, `--host-timeout`, `--qemu-timeout`,
`--cpu-limit`), which may meet it on one run and miss it on another.
It is rewritten after every seed, so a campaign stopped early keeps its counts; a
long campaign runs a copy of MCC (`--mcc`), so that rebuilding the tree meanwhile
does not change the compiler under test.
A failure is one of `wrong-code` (output or exit code differs), `run-crash`,
`run-timeout`, `mcc-reject` (MCC rejected valid C), `mcc-crash` (a signal or a
sanitizer report), `mcc-timeout`, `mcc-valgrind`, `asm-fail` (the assembler
rejected MCC's output) and `link-fail`; the failing seed's program and logs stay
in `failures/<seed>`, a passing seed leaves nothing behind.

`--reduce N` (or `reduce SEED CONFIG LEVEL` later) runs `cvise` with an
interestingness test that keeps the failure kind fixed: the program must stay
valid C that Clang accepts with every warning off (`-Wno-everything`; `-w` would
silence the next ones too) but those that mark undefined behavior, as errors
(uninitialized reads, missing returns, implicit declarations, bad pointer and
function pointer conversions, library functions redeclared, printf formats) and
fail the same way (for a rejection, a crash or an assembler error, with the same
message); a case that runs (wrong code, a run crash or timeout) must also stay
clean under ASan and UBSan, and under MemorySanitizer (a reduction can come to read
memory never written, which the warnings see only in part), and Clang's builds at
`-O0` and `-O2` must agree (behavior left undefined often differs between them).
The sanitizers run on the host only: a case reduced for a 32-bit target can come to
rely on behavior undefined there alone (a 32-bit `long` overflowing), so a reduced
wrong-code case is checked against Clang for that target, and by reading, before it
becomes a test. It reduces MCC's own
preprocessed program (`mcc -E`) when that still fails, so the result needs no
headers. `bisect` compiles a reduced case at every level, then at the failing level
once per optimization pass with that pass disabled (MCC's `-fdisable-pass=NAME`,
`anvil_pass_find` and `anvil_pass_manager_disable`), and prints the passes whose
absence makes it pass; a failure no pass changes lies in code generation
preparation, the MachineIR passes, the allocator or a printer.

**4. Sanitizers.** `make sanitize` builds the library and MCC with Clang's
AddressSanitizer and UndefinedBehaviorSanitizer apart from the normal build
(`lib/sanitize/libanvil.a`, `samples/mcc/mcc-sanitize`; `SANITIZE=...` selects
other sanitizers for `make` and `make -C samples/mcc`). `make test-sanitize` runs
`make tests` under them, `make test-sanitize-mcc` the MCC execution corpus at every
level compiled by the sanitizer MCC (`run_exec_tests.sh --mcc=PATH`), and
`make test-valgrind` the regressions under valgrind's memcheck. LeakSanitizer is
off in these targets: it cannot run under a ptrace sandbox.

**5. MVS 3.8 (S/370).** `tests/run_tk5.py` assembles, links and runs the S/370
form under MVS 3.8: TK5 (a ready-made MVS 3.8j system) on Hercules. It sends
jobs to TK5's card reader socket (port 3505) and reads their output from its
printer file (`prt/prt00e.txt`); Assembler XF (IFOX00) assembles, the linkage
editor links with PDPCLIB (GCCMVS's C library, which TK5 holds), and the
program's return code is its step's condition code:

```sh
python3 tests/run_tk5.py --tk5 DIR --start asm build/s370/*.s
samples/mcc/mcc --target=s370-mvs -std=c99 -O2 -I samples/mcc/includes -o os_linkage.s tests/tk5/os_linkage.c
python3 tests/run_tk5.py --tk5 DIR --start run --driver tests/tk5/os_linkage_driver.c \
    --expect tests/tk5/os_linkage.expected os_linkage.s
samples/mcc/mcc --target=s370-mvs -std=c99 -O2 -I samples/mcc/includes -o os_main.s tests/tk5/os_main.c
python3 tests/run_tk5.py --tk5 DIR --start run --expect tests/tk5/os_main.expected os_main.s
samples/mcc/mcc --target=s370-mvs -std=c99 -O2 -I samples/mcc/includes -o float_limits.s tests/tk5/float_limits.c
python3 tests/run_tk5.py --tk5 DIR --start run --driver tests/tk5/float_limits_driver.c \
    --expect tests/tk5/float_limits.expected float_limits.s
python3 tests/run_tk5.py --tk5 DIR --start exec --mcc-flags=-O2 \
    --ppc32-sysroot ~/.local/share/cross-sysroots/ppc32/usr/powerpc-linux-gnu samples/mcc/tests/exec/*.c
```

`asm` reports each file whose assembly does not end at return code 0
(`--listing FILE` keeps the failing jobs' listings, whose `IFOnnn` lines name
the statements Assembler XF rejects). `run` compiles a C driver with GCCMVS
(`--driver`), assembles the files, links them with a stub that references
PDPCLIB's start-up `@@CRT0` (which obtains the stack and calls `MAIN`), runs the
program and checks its return code and, with `--expect`, that each line of the
file is a whole line of the program's output, in order (what the job prints
between the linkage editor's listing and the mark a last step prints).
`exec` compiles each C program with MCC (`--target=s370-mvs`, `--mcc-flags`),
runs it under MVS and compares its output lines (standard output, then
standard error) and return code (its low 8 bits) with clang's build of it: by
default on the host, for an ILP32 target it runs (32-bit PowerPC, else x86
with `-m32`: `tests/host_arch.sh`) with `-funsigned-char`, or with
`--ppc32-sysroot` as 32-bit PowerPC Linux under qemu-user (ILP32, unsigned
`char` and big-endian, as S/370). It prints PASS, FAIL with the reason (MCC's
error, the names the link leaves unresolved, an abend, the first differing
line) or SKIP for each. MCC writes strings and character constants in
IBM-1047 there, as PDPCLIB reads them (`-fexec-charset`). DIR is a copy of
TK5, which one harness uses at a time: the jobs write its spool and printer
files. `--start` starts Hercules on DIR (it refuses while any Hercules process
runs) and shuts MVS and that Hercules down at the end; without it TK5 must
already be running. TK5's Linux Hercules needs its binaries to be executable
and the host's `libbz2.so.1.0`. Only S/370 runs there: MVS 3.8 has neither
31-bit nor 64-bit addressing (doc/MAINFRAME.md, "Validation boundary").

### Debugging Backend Issues

1. **Print IR before codegen:**

```c
void debug_print_func(anvil_func_t *func)
{
    printf("Function: %s\n", func->name);
    for (anvil_block_t *bb = func->blocks; bb; bb = bb->next) {
        printf("  Block: %s\n", bb->name);
        for (anvil_instr_t *i = bb->first; i; i = i->next) {
            printf("    Op: %d, Operands: %zu\n", i->op, i->num_operands);
        }
    }
}
```

2. **Add verbose output to backend:**

```c
static void emit_instr(backend_t *be, anvil_instr_t *instr)
{
    #ifdef DEBUG
    anvil_strbuf_appendf(&be->code, "; DEBUG: op=%d operands=%zu\n",
                          instr->op, instr->num_operands);
    #endif
    
    switch (instr->op) {
        // ...
    }
}
```

3. **Verify generated assembly:**

```bash
# For x86
as -o test.o test.s && objdump -d test.o

# For mainframe (if you have HLASM)
hlasm test.asm
```

## Common Pitfalls

### Memory Management

```c
// WRONG: Forgetting to free
char *output = NULL;
anvil_module_codegen(mod, &output, NULL);
// output is leaked!

// CORRECT: Always free output
char *output = NULL;
anvil_module_codegen(mod, &output, NULL);
// ... use output ...
free(output);
```

### Backend Cleanup and Reset

Backends must implement proper cleanup to avoid memory leaks and dangling pointers:

```c
// cleanup: Free all backend resources
static void myarch_cleanup(anvil_backend_t *be)
{
    if (!be || !be->priv) return;
    myarch_backend_t *priv = be->priv;
    anvil_strbuf_destroy(&priv->code);
    free(priv->stack_slots);  // Free arrays
    free(priv->strings);
    free(priv);
    be->priv = NULL;
}

// reset: Clear cached IR pointers (called before module destruction)
static void myarch_reset(anvil_backend_t *be)
{
    if (!be || !be->priv) return;
    myarch_backend_t *priv = be->priv;
    
    // Clear stack_slots (contain pointers to anvil_value_t)
    priv->num_stack_slots = 0;
    
    // Clear string table (contain pointers to string data)
    priv->num_strings = 0;
    
    // Reset counters
    priv->label_counter = 0;
}
```

**Why `reset` is important:**
- Backends cache pointers to `anvil_value_t` in stack slots and string tables
- When `anvil_ctx_destroy()` is called, modules are destroyed (freeing IR values)
- If backend still holds pointers to freed values → **dangling pointers**
- `reset` is called BEFORE module destruction to clear these cached pointers

### Null Checks

```c
// WRONG: No null check
void process(anvil_value_t *val)
{
    printf("Type: %d\n", val->type->kind);  // Crash if val is NULL
}

// CORRECT: Check for null
void process(anvil_value_t *val)
{
    if (!val) return;
    printf("Type: %d\n", val->type->kind);
}
```

### Type Mismatches

```c
// WRONG: Assuming types match
anvil_value_t *result = anvil_build_add(ctx, i32_val, i64_val, "result");
// Undefined behavior!

// CORRECT: Ensure types match
anvil_value_t *extended = anvil_build_zext(ctx, i32_val,
                                            anvil_type_i64(ctx), "ext");
anvil_value_t *result = anvil_build_add(ctx, extended, i64_val, "result");
```

### Backend Register Clobbering

```c
// WRONG: Using same register for both operands
emit_load_value(be, instr->operands[0], R0);
emit_load_value(be, instr->operands[1], R0);  // Clobbers first operand!
emit("ADD R0, R0");  // Wrong result

// CORRECT: Use different registers
emit_load_value(be, instr->operands[0], R0);
emit_load_value(be, instr->operands[1], R1);
emit("ADD R0, R1");
```

### Mainframe-Specific Issues

```c
// WRONG: Using LM to restore all registers including R15
emit("LM R14,R12,12(R13)");  // Overwrites return value in R15!

// CORRECT: Restore R14 and R0-R12 separately
emit("L R14,12(,R13)");      // Restore return address only
emit("LM R0,R12,20(R13)");   // Restore R0-R12, skip R14 and R15

// z/Architecture: the save area's layout belongs to the linkage
emit("STMG R14,R12,24(R13)");  // ANVIL's arena (ANVIL_ABI_MVS): R14 at 24
emit("STMG R14,R12,8(R13)");   // the F4SA of the OS linkage (ANVIL_ABI_MVS_OS): R14 at 8
```

## Performance Optimization

### String Buffer Usage

```c
// WRONG: Many small appends
for (int i = 0; i < 1000; i++) {
    anvil_strbuf_appendf(&sb, "%d", i);
}

// BETTER: Batch when possible
char buf[8192];
int pos = 0;
for (int i = 0; i < 1000; i++) {
    pos += snprintf(buf + pos, sizeof(buf) - pos, "%d", i);
}
anvil_strbuf_append(&sb, buf);
```

### Avoid Redundant Loads

```c
// WRONG: Loading same value multiple times
emit_load_value(be, val, R0);
emit("STORE [addr1], R0");
emit_load_value(be, val, R0);  // Redundant!
emit("STORE [addr2], R0");

// CORRECT: Reuse loaded value
emit_load_value(be, val, R0);
emit("STORE [addr1], R0");
emit("STORE [addr2], R0");  // R0 still has the value
```

## Contributing

### Submitting Changes

1. Fork the repository
2. Create a feature branch
3. Make your changes
4. Add tests for new functionality
5. Ensure all tests pass
6. Submit a pull request

### Code Review Checklist

- [ ] Code follows style guidelines
- [ ] All functions have proper null checks
- [ ] Memory is properly managed (no leaks)
- [ ] New features have tests
- [ ] Documentation is updated
- [ ] Commit messages are clear

### Reporting Bugs

Include:
1. ANVIL version
2. Target architecture
3. Minimal reproducing code
4. Expected vs actual output
5. Any error messages

## Future Work

Areas that need development:

1. **Register Allocation**: A target-independent linear-scan allocator now exists
   (`src/machine/regalloc.c`, used by the MachineIR backends). It has no call-clobber
   model yet, so allocatable pools must be callee-saved (see Backend Development).
2. **Binary Output**: The current public output API supports text assembly only.
3. **Debug Info**: No DWARF support.
4. **More Architectures**: RISC-V, etc. (x86, x86-64, ARM64, PowerPC, and the
   mainframe family are implemented).
5. **Aggregate Support**: Struct/array handling is still limited on some backends.

## Resources

### Compiler Design

- "Engineering a Compiler" by Cooper & Torczon
- "Modern Compiler Implementation" by Appel
- LLVM documentation (llvm.org)

### x86/x86-64

- Intel Software Developer Manuals
- AMD64 Architecture Programmer's Manual
- System V ABI specification

### IBM Mainframe

- z/Architecture Principles of Operation (SA22-7832)
- z/OS MVS Programming: Assembler Services Guide
- HLASM Language Reference

### Online Resources

- Godbolt Compiler Explorer (godbolt.org)
- OSDev Wiki (wiki.osdev.org)
- IBM Documentation (ibm.com/docs)
