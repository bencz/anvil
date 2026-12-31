# MCC - Micro C Compiler

MCC is a small C compiler sample built on ANVIL. Its main purpose in this repository is to stress the generic ANVIL pipeline: frontend-generated source IR, source verification, target-independent optimization, backend selection, and final assembly generation.

## Features

- **C89/ANSI C baseline** with selected C99/C11/C23/GNU extensions
- **UTF-8 source**: extended identifiers by each standard's rules (C99 and
  C11 Annex D, C23 XID), raw or as universal character names, carried to the
  symbols ANVIL prints; ill-formed UTF-8 and characters that only look like
  ASCII punctuation (`U+037E GREEK QUESTION MARK` for `;`) are reported at
  their line and column with a note ([docs/LEXER.md](docs/LEXER.md), "Unicode")
- **Preprocessor** with tested support for:
  - `#include` (local and system headers)
  - `#define` / `#undef` (object-like and function-like macros)
  - `#ifdef` / `#ifndef` / `#if` / `#elif` / `#else` / `#endif`
  - Conditional expressions with arithmetic and logical operators
  - `defined()` operator
  - `#pragma once`, `#pragma pack`, `#pragma STDC FENV_ACCESS ON|OFF|DEFAULT`
    (at file scope, until the next one; inside a function, where C places it
    before the block's declarations and statements, ON makes the whole
    function read the environment), `#error`, `#warning`, `#line` (other
    pragmas are diagnosed)
  - Stringification (`#`), token pasting (`##`), variadic macros, and `__VA_OPT__`
- **C type system and semantic analysis**:
  - Basic integer/floating types, including `_Bool` and `long long`
  - Type qualifiers: `const`, `volatile`
  - Storage classes: `auto`, `register`, `static`, `extern`, `typedef`
  - Derived types: pointers, arrays, structs, unions, enums, functions
  - `typedef` with multiple names (`typedef int INT, *PINT;`)
  - Nested structs and unions
  - Arrays in struct fields (`int data[10]`) and local VLAs through ANVIL dynamic alloca
  - Struct/union with embedded anonymous unions/structs
  - `__builtin_popcount`, `__builtin_clz`, `__builtin_ctz` (with their `l` and
    `ll` forms) and `__builtin_bswap16/32/64`, as ANVIL's bit counts and byte
    swaps; `__builtin_memcpy`, `__builtin_memmove`, `__builtin_memset` and
    `__builtin_memcmp`, as ANVIL's block memory operations; `__builtin_expect`,
    as an ANVIL branch hint
  - GNU modes: the function attributes `__attribute__((cold))` and
    `__attribute__((noreturn))` (ANVIL's cold and noreturn functions),
    `pure` (a function that only reads memory: ANVIL's read-memory effect,
    with the pointer capture and trap a call may still make) and `const`
    (one that touches no memory),
    and `malloc`, accepted with no effect (ANVIL has no fact for a fresh
    pointer); MCC refuses every other GNU attribute
- **Code generation through ANVIL**:
  - MCC emits architecture-independent ANVIL source IR.
  - ANVIL verifies and optimizes that IR before invoking a selected backend.
  - Any registered ANVIL backend can be selected with `-arch=...` (or `--target=...`). The mainframe targets
    also take a name of architecture, system and linkage: `s370-mvs`, `s370xa-mvs`, `s390-mvs` and
    `zarch-zos` select the OS linkage of MVS and z/OS (`ANVIL_ABI_MVS_OS`, what GCCMVS, PDPCLIB, COBOL and
    assembler programs call through, and AMODE 64 Metal C for integer and pointer arguments and results);
    `s370-arena`, `s370xa-arena`, `s390-arena` and `zarch-arena` ANVIL's arena linkage, the one `s370`,
    `s370_xa`, `s390` and `zarch` keep; `s390x-linux` is `s390x`. ANVIL's doc/MAINFRAME.md states the
    linkages; `tests/run_tk5.py` runs `s370-mvs` code under MVS 3.8. Under the OS linkage, and on the S/370
    targets (Assembler XF) under either, a lowercase name of at most 8 characters spells as GCCMVS spells it
    (uppercase, `_` as `@`: `__gtout` is `@@GTOUT`); the arena keeps `_` on the other HLASM targets.
    Strings and character constants are written in the execution character set: IBM-1047 on the mainframe
    HLASM targets, UTF-8 elsewhere (`-fexec-charset=` chooses; docs/LEXER.md, "Execution Character Set").
  - The executable stress suite currently validates the most complete runtime path available on the host.

The accepted `-std=` names select implemented subsets, not full ISO/GNU
conformance. See the authoritative [capability matrix](docs/C_STANDARDS.md).

## Building

```bash
# Build MCC (requires ANVIL library)
make

# Clean and rebuild
make clean && make
```

## Usage

```bash
# Compile C source to assembly for the host MCC was built for (x86-64, i386,
# ARM64 Linux or macOS, PowerPC, s390x or m68k Linux, Windows x64; without
# one, -arch is needed)
./mcc -o output.s input.c

# The default target's -arch name (with -arch=..., that target's)
./mcc -print-arch

# Without -fPIC, -fPIE, -fno-pic or -fno-pie, the host's code has the
# relocation model of the compiler MCC was built with where the backend has
# it: it links with cc's defaults; static ELF code (./mcc -print-reloc-model
# prints static: -fno-pie, or SystemZ and m68k) links with cc -no-pie
cc output.s -o program

# Compile multiple files into a single output
./mcc -o output.s main.c utils.c math.c

# With verbose output to see progress
./mcc -v -o output.s file1.c file2.c file3.c

# Specify target architecture through ANVIL
./mcc -arch=s370 -o output.asm input.c      # IBM S/370
./mcc -arch=s390 -o output.asm input.c      # IBM S/390
./mcc -arch=zarch -o output.asm input.c     # z/Architecture
./mcc -arch=s390x -o output.s input.c       # z/Architecture, Linux s390x (ELF, GNU assembler)
./mcc -arch=x86 -o output.s input.c         # x86 32-bit (pentium4, SSE2, as clang -m32)
./mcc -arch=x86 -mcpu=i486 -o output.s input.c # x86 32-bit with the x87 FPU
./mcc -arch=x86_64 -o output.s input.c      # x86-64
./mcc -arch=arm64 -o output.s input.c       # ARM64 (Linux)
./mcc -arch=arm64_macos -o output.s input.c # ARM64 (Apple Silicon/macOS)

# Mainframe targets by architecture, system and linkage (-arch= or --target=)
./mcc --target=s370-mvs -o output.asm input.c   # S/370, the OS linkage of MVS (Assembler XF, MVS 3.8)
./mcc --target=s370xa-mvs -o output.asm input.c # S/370-XA, the OS linkage of MVS
./mcc --target=s390-mvs -o output.asm input.c   # S/390, the OS linkage of MVS
./mcc --target=zarch-zos -o output.asm input.c  # z/Architecture, the OS linkage of z/OS (F4SA)
./mcc --target=zarch-arena -o output.asm input.c # ANVIL's arena linkage, as -arch=zarch
./mcc --target=s390x-linux -o output.s input.c  # as -arch=s390x

# Add include paths
./mcc -Iincludes -o output.asm input.c

# Set optimization level
./mcc -O2 -o output.asm input.c

# Pick the CPU model (instruction choices follow its features): any name or
# alias of ANVIL's catalogue (doc/API.md, "Supported CPU Models"), such as
# x86-64-v3, sapphirerapids, znver4, power9, z15
./mcc -O3 -mcpu=haswell -o output.s input.c

# The widest vectors the vectorizers form, in bits (a power of two, or none for
# the target's preferred width, up to what the CPU runs; anvil_ctx_set_vector_width_limit)
./mcc -O3 -mprefer-vector-width=128 -o output.s input.c

# Floating-point policies: FP lanes vectorize by default (results unchanged,
# -fno-fp-vectorize keeps scalar code); reassociation and contraction are off
# by default
./mcc -O3 -fassociative-math -ffp-contract=fast -o output.s input.c
./mcc -O2 -fno-fp-vectorize -o output.s input.c

# Instruction scheduling by the CPU model: on for in-order cores (Cortex-A53,
# G3, POWER6, z10, the 486..., and so the default CPUs of PowerPC 32 and
# SystemZ) from -O2; -fschedule-insns turns it on for every model,
# -fno-schedule-insns off (anvil_ctx_set_scheduling)
./mcc -O2 -mcpu=cortex-a53 -fno-schedule-insns -o output.s input.c

# The FP environment (exception flags, rounding mode) is not read by default,
# as in clang: FP operations may be computed ahead of a branch or dropped
# when unused.  #pragma STDC FENV_ACCESS ON, -frounding-math or
# -ffp-model=strict keep them where the program runs them
# (anvil_func_set_fp_environment_access); -fno-rounding-math and
# -ffp-model=precise restore the default
./mcc -O2 -frounding-math -o output.s input.c

# sqrt/sqrtf run as the target's square-root instruction; the library is
# called only for a NaN result (errno).  Other standard routines (math,
# <ctype.h>, the reading <string.h> routines, abs) carry the effects C fixes
# for them, so ANVIL keeps loads across them and drops unused pure calls;
# memcpy, memmove, memset and memcmp run as ANVIL's block operations
# (inline for small constant sizes), as do copies and zeroing of large
# structs, and loops that only fill or copy memory one element per pass;
# a call that never returns (exit, abort, a _Noreturn function) is laid out
# as a cold path.  -fno-math-errno also clears the math routines' errno
# write; -fno-builtin / -ffreestanding keep every library call as written
# and those loops as loops.
./mcc -O2 -fno-math-errno -o output.s input.c

# Strings and character constants in another execution character set: UTF-8
# (the default but on the MVS and z/OS targets), IBM-1047 (their default,
# '\n' as the NL character 0x15) or IBM-037.  The preprocessor works in the
# source's UTF-8; octal and hexadecimal escapes and u8 literals are kept.
./mcc --target=s370-mvs -fexec-charset=IBM-037 -o output.asm input.c

# Signed int arithmetic (+, -, * and unary - on int and wider) cannot overflow in ISO C;
# MCC tells ANVIL so (no-wrap), which lets it widen and reassociate index
# arithmetic.  -fwrapv makes signed overflow wrap instead.  An overflowing
# integer constant expression wraps either way, with clang's warning.
./mcc -O2 -fwrapv -o output.s input.c

# Source-level debug information in DWARF: the line table (each statement and
# expression at its line and column), the functions, the types, the globals,
# and at -O0 the parameters and locals in their frame slots (gdb prints them
# by name).  At -O1 and above the lines, the functions, the globals and the
# locals that stay in memory (address taken) keep their values; a local
# promoted to registers is shown without one.  Typedef names are not kept:
# MCC resolves them while parsing.
./mcc -g -O0 -o output.s input.c

# Leave one optimization pass out (repeatable; NAME as ANVIL's pass table spells
# it, such as gvn or inline; an unknown name lists them): bisects a miscompilation
./mcc -O2 -fdisable-pass=inline -fdisable-pass=gvn -o output.s input.c

# ISO C's effective-type rules keep a read of one scalar type from seeing a
# store of another; MCC tags loads and stores with ANVIL alias classes for
# them, so an int read stays in a register across float stores.
# -fno-strict-aliasing drops the tags for code that breaks the rules.
./mcc -O2 -fno-strict-aliasing -o output.s input.c

# Check syntax only (multiple files supported)
./mcc -fsyntax-only file1.c file2.c

# Dump AST (for debugging)
./mcc -ast-dump input.c

# Dump ANVIL IR before backend code generation
./mcc -dump-ir -o output.s input.c

# Compile, assemble/link, execute, and compare against the native compiler
make test-exec

# UTF-8 source, extended identifiers and their diagnostics; --compare also
# checks that clang and gcc accept or reject each case as the standard says
make test-unicode
python3 tests/unicode/run_unicode_tests.py --mcc ./mcc --compare

# Kernels against a reference compiler: same output, best-of-N time, .text size
tests/bench/run_bench.sh --cc=clang --opt=-O2 --runs=3
```

## Standard Library Headers

MCC includes a minimal set of C89 standard library headers in the `includes/` directory:

| Header | Description |
|--------|-------------|
| `stddef.h` | Common definitions (`NULL`, `size_t`, `ptrdiff_t`, `offsetof`) |
| `stdarg.h` | Variable argument handling (`va_list`, `va_start`, `va_arg`, `va_end`) |
| `limits.h` | Implementation limits (`INT_MAX`, `CHAR_BIT`, etc.) |
| `float.h` | Floating-point characteristics |
| `stdio.h` | Standard I/O (declarations only) |
| `stdlib.h` | General utilities (declarations only) |
| `string.h` | String handling (declarations only) |
| `ctype.h` | Character classification |
| `math.h` | Mathematics (declarations only) |
| `errno.h` | Error codes |
| `assert.h` | Diagnostics |
| `time.h` | Date and time |
| `signal.h` | Signal handling |
| `setjmp.h` | Non-local jumps |

**Note:** These headers provide declarations only. The actual implementations must be provided by a runtime library.
What differs between targets and their C libraries lives in `includes/targets/<name>/`, searched before each `-I`
directory for the target model that names it (`include_subdirectory`, `src/target.c`): the psABIs' `va_list`, the
Windows CRT's and Darwin's `assert`, the Windows CRT's standard streams and, on `s370`, `s370_xa` and `s390` under
the OS linkage (`s370-mvs`, `s370xa-mvs`, `s390-mvs`; `include_abi`), those of PDPCLIB, GCCMVS's C library, which
reaches them through functions (`__gtin`, `__gtout`, `__gterr`). The target's floating-point format
(`anvil_ctx_get_fp_format`) adds its own directory the same way (`mcc_target_float_include_subdirectory`):
`includes/targets/hfp` holds `<float.h>`'s and `<math.h>`'s values for IBM hexadecimal floating point
(`anvil_target_float.h`, `anvil_target_math.h`: radix 16, `HUGE_VAL` the largest double, `INFINITY` a float
constant that overflows, no `NAN`), and `includes/` the IEEE 754 ones every other format takes.

## Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                      Source Code (.c)                        │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                      Preprocessor                            │
│  (#include, #define, #ifdef, macro expansion)               │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                         Lexer                                │
│  (Tokenization: identifiers, keywords, literals, operators) │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                         Parser                               │
│  (Recursive descent, builds AST)                            │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                    Semantic Analysis                         │
│  (Type checking, symbol resolution, scope management)       │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                    Code Generator                            │
│  (AST → ANVIL Source IR)                                    │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                         ANVIL                                │
│  (Verifier → Optimizer → selected backend → assembly)       │
└─────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌─────────────────────────────────────────────────────────────┐
│                    Assembly Output (.s)                      │
└─────────────────────────────────────────────────────────────┘
```

## Project Structure

```
mcc/
├── include/            # Header files
│   ├── mcc.h           # Main header (includes all others)
│   ├── lexer.h         # Lexer interface
│   ├── token.h         # Token definitions (100+ token types)
│   ├── preprocessor.h  # Preprocessor interface
│   ├── ast.h           # AST node definitions (40+ node types)
│   ├── parser.h        # Parser interface
│   ├── types.h         # C type system
│   ├── symtab.h        # Symbol table
│   ├── sema.h          # Semantic analysis
│   └── codegen.h       # Code generator interface
├── src/                # Implementation files
│   ├── main.c          # Entry point, command-line parsing
│   ├── context.c       # Compiler context, memory management
│   ├── lexer/          # Modular lexer
│   ├── preprocessor/   # Modular preprocessor
│   ├── parser/         # Recursive descent parser
│   ├── ast/            # AST utilities and dumps
│   ├── types.c         # Type system implementation
│   ├── symtab.c        # Symbol table implementation
│   ├── sema/           # Modular semantic analysis
│   └── codegen/        # ANVIL code generator
├── tools/              # gen_unicode_tables.py: the lexer's Unicode tables
├── includes/           # C standard library headers
│   ├── stdio.h, stdlib.h, string.h, ...
├── tests/              # Test programs
│   ├── simple_struct.c     # Basic struct test
│   ├── struct_test.c       # Complex struct test
│   ├── bitwise.c           # Bitwise operations test
│   ├── preprocessor_test.c # Preprocessor test
│   ├── typedef_simple.c    # Basic typedef test
│   ├── typedef_multi.c     # Multiple typedef names test
│   ├── advanced_types.c    # Advanced types (typedef, nested structs, unions)
│   ├── multi_file/         # Multi-file compilation tests
│   │   ├── main_test.c     # Main file with external function calls
│   │   ├── math_funcs.c    # Math functions (add, subtract, multiply, square)
│   │   └── utils.c         # Utility functions (abs_val, max, min)
│   └── ...
├── docs/               # Documentation
│   ├── ARCHITECTURE.md # Detailed architecture
│   ├── LEXER.md        # Lexer documentation
│   ├── PARSER.md       # Parser documentation
│   ├── CODEGEN.md      # Code generator documentation
│   └── ...
├── Makefile
└── README.md
```

## C89 Language Support

### Supported

- All C89 declarations and statements
- All C89 expressions and operators
- Function definitions and prototypes
- Structs, unions, enums
- Nested structs and unions
- `typedef` for type aliases
- Pointers and arrays
- Type casts
- Preprocessor directives (`#if`, `#elif`, `#else`, `#endif`, `#ifdef`, `#ifndef`, `#define`, `#include`)
- Selected C99/C11/C23/GNU syntax used by the test suite, including `long long`, `_Bool`, C99 for-loop declarations, VLAs, `_Generic`, `_Static_assert`, `typeof`, and statement expressions

### Current Limitations

- `_Complex`/`_Imaginary`, ABI-compatible `long double`, `__attribute__((packed))`
  and unimplemented pragmas are rejected rather than partially lowered
- Full external C runtime implementation; bundled headers mostly provide declarations

## License

Same as ANVIL (Unlicense)
