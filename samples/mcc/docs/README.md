# MCC Documentation

This directory contains detailed documentation for the MCC (Micro C Compiler) project, designed to help developers understand the compiler's architecture and implementation.

## Documentation Index

| Document | Description |
|----------|-------------|
| [ARCHITECTURE.md](ARCHITECTURE.md) | High-level overview of the compiler architecture |
| [C_STANDARDS.md](C_STANDARDS.md) | **C language standards (C89, C99, C11, etc.) and feature system** |
| [LEXER.md](LEXER.md) | Lexer/tokenizer documentation |
| [PREPROCESSOR.md](PREPROCESSOR.md) | C preprocessor documentation |
| [PARSER.md](PARSER.md) | Parser and AST documentation |
| [TYPES.md](TYPES.md) | Type system documentation |
| [SEMA.md](SEMA.md) | Semantic analysis documentation |
| [OPTIMIZATION.md](OPTIMIZATION.md) | **AST optimization system and passes** |
| [CODEGEN.md](CODEGEN.md) | Code generator and ANVIL integration |

## Quick Reference

### Building

MCC links against the parent ANVIL static library and is built with the
modular Makefile (`Makefile` + `mk/*.mk`):

```bash
make            # build ./mcc (default target)
make clean      # remove build artifacts and test outputs
make install    # copy ./mcc to ../../bin/
make help       # list all build and test targets
```

Build configuration lives in `mk/config.mk`:
- `CC = gcc`, links `LDLIBS = $(ANVIL_ROOT)/lib/libanvil.a`
- `CFLAGS = -Wall -Wextra -std=c99 -D_DEFAULT_SOURCE -g ...`

`-D_DEFAULT_SOURCE` is required: under `-std=c99` the POSIX `strdup`
prototype is not exposed by glibc, and this macro re-enables it without
pulling in C11-only declarations (e.g. the C11 `assert`/`static_assert`
macro). Source dirs (`include`, `src/preprocessor`, `src/lexer`,
`src/parser`, `src/sema`, `src/codegen`, `src/ast`) are added to
the include path so the modular subsystems can share internal headers.

### Compilation Pipeline

```
Source (.c) → Preprocessor → Lexer → Parser → Sema → ANVIL IR Codegen → ANVIL IR Optimizer → ANVIL Backend → Assembly
```

### Multi-File Compilation

MCC supports compiling multiple source files into a single output:

```bash
# Compile multiple files
./mcc -o output.s file1.c file2.c file3.c

# With verbose output to see progress
./mcc -v -arch=x86_64 -o output.s main.c utils.c math.c

# Check syntax of multiple files
./mcc -fsyntax-only file1.c file2.c
```

All files share:
- A common symbol table (functions/variables visible across files)
- A single ANVIL module (all code in one output)
- Shared type context

### Key Data Structures

| Structure | File | Purpose |
|-----------|------|---------|
| `mcc_context_t` | mcc.h | Compiler context, chunked arena memory, effective features |
| `mcc_c_std_t` | c_std.h | C language standard enum (C89, C99, etc.) |
| `mcc_c_features_t` | c_std.h | Scalable feature set (256 features) |
| `mcc_feature_id_t` | c_std.h | Feature identifier enum |
| `mcc_token_t` | token.h | Token representation |
| `mcc_lexer_t` | lexer.h | Lexer state |
| `mcc_preprocessor_t` | preprocessor.h | Preprocessor state |
| `mcc_ast_node_t` | ast.h | AST node |
| `mcc_parser_t` | parser.h | Parser state |
| `mcc_type_t` | types.h | Type representation |
| `mcc_symtab_t` | symtab.h | Symbol table |
| `mcc_sema_t` | sema.h | Semantic analyzer |
| `mcc_codegen_t` | codegen.h | Code generator |

### Source Files Overview

| File | Lines | Description |
|------|-------|-------------|
| `c_std.c` | ~500 | C language standards and feature system |
| `context.c` | ~345 | Compiler context, non-relocating chunked arena, feature checking, `mcc_arch_to_anvil()` |
| `types.c` | ~600 | Type system with architecture-specific sizes from ANVIL |

**Modular Components:**

| Directory | Files | Description |
|-----------|-------|-----------|
| `src/ast/` | 3 files | Modular AST utilities and dump functions |
| `src/lexer/` | 9 files | Modular lexer with C standard support |
| `src/preprocessor/` | 7 files | Modular preprocessor with C standard support |
| `src/parser/` | 6 files | Modular parser with C standard support |
| `src/sema/` | 6 files | Modular semantic analyzer with C standard support |
| `src/codegen/` | 5 files | Modular code generator that emits ANVIL source IR |

### Test Suite

Tests are organized by C standard in the `tests/` directory:

| Directory | Standard | Description |
|-----------|----------|-----------|
| `tests/c89/` | C89 | Basic types, control flow, operators, functions, structs, typedef, preprocessor |
| `tests/c99/` | C99 | Comments, declarations, literals, preprocessor, types |
| `tests/c11/` | C11 | Anonymous structs, `_Generic`, keywords, `_Static_assert` |
| `tests/c23/` | C23 subset | Keywords, literals, `typeof`, preprocessing |
| `tests/gnu/` | GNU | GNU extensions (in progress) |
| `tests/cross/` | Cross | Cross-standard tests (C99 in C89, C11 in C99, etc.) |

**Running Tests:**

The build system uses modular Makefiles in `mk/` for organized test targets:

```bash
# Syntax Tests (using -fsyntax-only)
make test              # Run all syntax tests
make test-syntax-c89   # Run C89 syntax tests only
make test-syntax-c99   # Run C99 syntax tests only
make test-syntax-c11   # Run C11 syntax tests only
make test-syntax-c23   # Run C23 syntax tests only
make test-syntax-gnu   # Run GNU extension tests
make test-quick        # Quick test (C89 only)

# Code Generation Tests
make test-codegen           # Basic code generation tests
make test-codegen-x86_64    # x86_64 code generation
make test-codegen-arm64     # ARM64 code generation
make test-codegen-arm64-macos  # ARM64 macOS code generation
make test-codegen-s370      # S/370 code generation
make test-codegen-multifile # Multi-file compilation, also per file, linked and run
make test-codegen-all-arch  # All architectures

# Cross-Standard Tests
make test-cross        # Verify warnings for features in older standards

# Combined
make test-all          # Run all tests (syntax + codegen + cross)

# Help
make help              # Show all available targets
```

`make test-exec` is the runtime stress suite. It compiles MCC output, assembles/links it with the native toolchain, executes the generated binary, and compares output/exit status with the native compiler.
Without `--arch` it tests MCC's default target, the host's (`mcc -print-arch`). Its code has the relocation model of
the compiler MCC was built with where the backend has it, so it links with the reference compiler's defaults; static
code (`mcc -print-reloc-model`: `--mcc-flags` with `-fno-pie` or `-fno-pic`, another target, as `--arch=x86` on an
x86-64 host, or a backend without position-independent code) links as an ELF program with `-no-pie` (`mcc_link_flags`
in `tests/host_arch.sh`): a linker that makes position-independent executables refuses some static references (ARM64's
page-relative address of a shared library's data, `stdout`; i386's text relocations).

**Execution Tests (`tests/exec/run_exec_tests.sh`):**

```bash
# Run all execution tests (compares MCC output with native compiler)
./run_exec_tests.sh

# With specific optimization level
./run_exec_tests.sh -O0          # No optimization
./run_exec_tests.sh -Og          # Debug-friendly optimization
./run_exec_tests.sh -O1          # Basic optimization
./run_exec_tests.sh -O2          # Standard optimization
./run_exec_tests.sh -O3          # Aggressive optimization

# Run with all optimization levels
./run_exec_tests.sh --all-opts

# Compare assembly size with Clang
./run_exec_tests.sh --compare-clang arithmetic.c

# Run single test with optimization
./run_exec_tests.sh -O2 loops.c

# Show help
./run_exec_tests.sh --help
```

**Cross-Standard Tests:**

| Test | Description |
|------|-------------|
| `c99_in_c89.c` | C99 features compiled with `-std=c89` (should warn) |
| `c11_in_c99.c` | C11 features compiled with `-std=c99` (should warn) |
| `c11_in_c89.c` | C11 features compiled with `-std=c89` (should warn) |
| `c23_in_c11.c` | C23 features compiled with `-std=c11` (should warn) |
| `c23_in_c89.c` | C23 features compiled with `-std=c89` (should warn) |

**Legacy Tests:**

| Test | Description |
|------|-------------|
| `typedef_simple.c` | Basic typedef (`typedef int INT;`) |
| `typedef_multi.c` | Multiple typedef names (`typedef int A, *PA;`) |
| `advanced_types.c` | Typedef, nested structs, unions, arrays in structs |
| `struct_test.c` | Complex struct with nested structs |
| `preprocessor_test.c` | `#if`, `#elif`, `#else`, `#define`, macros |
| `bitwise.c` | Bitwise operations (`&`, `|`, `^`, `~`, `<<`, `>>`) |
| `simple_struct.c` | Basic struct with member access |
| `multi_file/` | Multi-file compilation tests |
| `multi_file_linkage/` | Static and external names across units, run against clang by `run_multi_file_linkage.sh` (the host's target, and i386 on x86-64; the other targets assembled) and `tests/run_qemu.py` (ARM64, PowerPC) |

### C Language Standards

MCC supports multiple C language standards via the `-std=` flag:

```bash
./mcc -std=c89 -o output.s input.c   # ANSI C89 (default)
./mcc -std=c99 -o output.s input.c   # ISO C99
./mcc -std=gnu99 -o output.s input.c # GNU dialect of C99
```

See [C_STANDARDS.md](C_STANDARDS.md) for complete documentation of:
- Supported standards (C89, C90, C99, C11, C17, C23, GNU variants)
- Feature differences between standards
- 256-feature scalable feature system
- Predefined macros per standard

### Supported C89 Features

**Types:**
- Basic: `void`, `char`, `short`, `int`, `long`, `float`, `double`
- Qualifiers: `const`, `volatile`
- Storage: `auto`, `register`, `static`, `extern`, `typedef`
- Derived: pointers, arrays, structs, unions, enums, functions
- `typedef` for type aliases
- Nested structs and unions
- Struct/union with embedded anonymous unions/structs

**Statements:**
- Control: `if`, `else`, `switch`, `case`, `default`
- Loops: `while`, `do`, `for`
- Jumps: `break`, `continue`, `return`, `goto`
- Labels: named labels, `case`, `default`

**Expressions:**
- All C89 operators with correct precedence
- Function calls
- Array subscripting
- Struct/union member access (`.` and `->`)
- Type casts
- `sizeof`

**Preprocessor:**
- `#define`, `#undef`
- `#include`
- `#if`, `#ifdef`, `#ifndef`, `#elif`, `#else`, `#endif`
- `#error`, `#warning`, `#line`, `#pragma`
- `defined()` operator
- Arithmetic and logical expressions

### Debug and Dump Options

MCC provides several options for debugging and inspecting compiler internals:

```bash
# Dump AST (Abstract Syntax Tree)
./mcc -dump-ast input.c

# Dump semantic analysis info (symbol table, types, declarations)
./mcc -dump-sema input.c

# Verbose semantic dump (complete detailed information)
./mcc -dump-sema-verbose input.c

# Dump ANVIL IR (intermediate representation)
./mcc -dump-ir input.c
```

The `-dump-sema-verbose` option shows:
- Type context (pointer size, primitive type sizes)
- Complete symbol table with all flags and attributes
- All declarations from AST with local variables
- C23 attributes (`[[nodiscard]]`, `[[deprecated]]`, etc.)

See [SEMA.md](SEMA.md) for detailed documentation of dump output.

### Target Architectures

| Architecture | Output | Calling Convention |
|--------------|--------|-------------------|
| S/370 | HLASM | MVS linkage |
| S/370-XA | HLASM | MVS linkage |
| S/390 | HLASM | MVS linkage |
| z/Architecture | HLASM | MVS linkage |
| x86 | AT&T | cdecl |
| x86-64 | AT&T | System V AMD64 |
| PowerPC 32/64 | GAS | AIX/ELF-style emitters |
| PowerPC 64 LE | GAS | ELF little-endian |
| ARM64 | GAS | AAPCS64 (Linux), currently the reference MachineIR backend path |
| ARM64 macOS | GAS | Darwin ABI (Apple Silicon), currently the primary executable stress-test target on macOS |
| m68k | GAS (Motorola) | Linux m68k System V; `-mcpu=` 68000 ... 68060, cpu32, 5206, 5208, 5475 (default 68020) |

The target is selected with `-arch=<name>`. The driver (`parse_arch()` in
`src/main.c`) accepts these names (aliases in parentheses):
`x86`, `x86_64` (`x64`), `s370`, `s370_xa` (`s370xa`), `s390`, `zarch` (`z`),
`ppc32` (`ppc`), `ppc64`, `ppc64le`, `arm64` (`aarch64`), `arm64_macos`
(`macos`), `m68k`. The default when no `-arch=` is given is the host MCC was
built for, from its compiler's predefined macros (`src/platform/posix/host.c`:
the processor's ELF target, x86-64, i386, ARM64, PowerPC 64 LE, 64 BE and
32, s390x or m68k, and on macOS ARM64 `arm64_macos`;
`src/platform/windows/host.c`: Windows x64). The ELF targets are Linux's: on
another system (FreeBSD, AIX), with x32, AArch64 ILP32, big-endian AArch64,
little-endian 32-bit PowerPC or big-endian ELFv2 PowerPC 64, on macOS on x86-64
or another processor, and on an Apple system other than macOS (iOS, watchOS
and the rest), MCC has no default and asks for `-arch=`;
`tests/platform/host_target.h` holds the same conditions for the tests. The
driver test checks that the two agree on the current host, and
`tests/check_host_conditions.py` (run by `make tests`) compares them, and
cobcy's, for every listed host through `clang --target=TRIPLE -E`. Without a
relocation flag, the host's code has the relocation model of the compiler MCC was built with
(position-independent for an executable when it predefines `__PIE__`) where the
backend has that form (SystemZ and m68k have none, R423: their code is static
and links with `cc -no-pie`), so it links with the host's `cc` defaults;
`-fPIC`, `-fPIE`, `-fno-pic` and `-fno-pie` choose one, and another target's
code has ANVIL's default for it (static on the ELF targets). `-print-arch`
prints the `-arch=` name of the target (the default, or the one given), and
`-print-reloc-model` the relocation model of its code (`static`, `pie` or
`pic`); MCC names targets that way everywhere (`-print-arch`, `-v`'s `Target:`
line, the diagnostics), `arm64_macos` included.

## For Assistants

When working with MCC code:

1. **Understanding the flow**: Start with ARCHITECTURE.md for the big picture
2. **Modifying parsing**: See PARSER.md for AST structure and grammar
3. **Adding operators**: Follow the chain: lexer → parser → sema → codegen
4. **Type issues**: Check TYPES.md and SEMA.md
5. **Code generation**: See CODEGEN.md for ANVIL API usage

### Common Tasks

**Adding a new keyword:**
1. Add token type in `include/token.h`
2. Add to keyword table in `src/lexer/lex_ident.c` with required feature
3. Add token name in `src/lexer/lex_token.c`
4. Handle in parser as needed

**Adding a new operator:**
1. Add token type in `include/token.h`
2. Add lexer recognition in `src/lexer/lex_operator.c`
3. Add to operator precedence in `src/parser/parse_expr.c`
4. Add type checking in `src/sema/sema_expr.c`
5. Add code generation in `src/codegen/codegen_expr.c`

**Adding a new statement:**
1. Add AST node type in `include/ast.h`
2. Add parsing in `src/parser/parse_stmt.c`
3. Add semantic analysis in `src/sema/sema_stmt.c`
4. Add code generation in `src/codegen/codegen_stmt.c`

**Adding a new expression:**
1. Add AST node type in `include/ast.h`
2. Add parsing in `src/parser/parse_expr.c`
3. Add semantic analysis in `src/sema/sema_expr.c`
4. Add code generation in `src/codegen/codegen_expr.c`

**Adding a new type:**
1. Add type kind in `include/types.h`
2. Add parsing in `src/parser/parse_type.c`
3. Add type creation in `src/types.c`
4. Add semantic analysis in `src/sema/sema_type.c`
5. Add code generation in `src/codegen/codegen_type.c`

**Adding a typedef:**
- Typedefs are handled in the parser
- `parse_declaration()` in `src/parser/parse_decl.c` registers typedef names
- `parse_type_specifier()` in `src/parser/parse_type.c` checks for typedef names
- `parse_statement()` in `src/parser/parse_stmt.c` checks if identifier is typedef

**Debugging tips:**
- Use `-dump-ast` to see the parsed AST
- Use `-dump-sema` to see the semantic analysis info (symbol table)
- Use `-dump-ir` to see the ANVIL IR before code generation
- Use `-Og` for debug-friendly optimization (minimal IR cleanup)
- Check `ctx->error_count` after each phase
- Add debug prints in specific functions
- Test with minimal C programs first
- Use `make test-exec` when changing codegen/backend-sensitive behavior; it verifies generated binaries against the native compiler.

**IR Dump example:**
```bash
# Generate assembly and IR dump
./mcc -arch=arm64_macos -dump-ir -o output.s input.c
# IR is written to output.s.ir
```

### Current Limitations

- Computed includes (`#include` with macro-expanded filename)

### Recent Improvements

- **Function Parameter Names**: Fixed `parse_function_suffix` to capture parameter names in function declarations
- **Struct Completeness**: Fixed parser to mark structs as `is_complete = true` after definition
- **C99 For Loop Declarations**: Full support for `for (int i = 0; ...)` with `init_decl` in AST
- **Enum Constants in Symbol Table**: Enum constants are now registered in the symbol table for lookup
- **Typedef with Enum**: Enum constants in `typedef enum { ... } Name;` are properly registered
- **Long Long Literals**: Code generator uses `anvil_const_i64` for `LL` and `ULL` suffixed literals
- **Integer Type Checking**: `TYPE_LONG_LONG` and `TYPE_BOOL` added to `mcc_type_is_integer()`
- **AST_DECL_LIST Support**: Multiple declarations (`int a, b, c;`) properly analyzed by sema
- **C99 `__func__`**: Predefined identifier returns current function name as string literal
- **C99 VLAs**: Variable Length Arrays recognized as complete types in C99 mode
- **Modular Semantic Analyzer**: Refactored `sema.c` into `src/sema/` with 6 modular files
- **C99 long long**: Added `mcc_type_llong()` and `mcc_type_ullong()` for 64-bit integer types
- **Multiple Typedef Names**: Support for `typedef int INT, *PINT, **PPINT;` syntax
- **Complex Declarators**: Full support for C declarator syntax including `int (*arr)[10]`, `int (*func)(int, int)`, etc.
- **Enum Constants**: Proper storage of enum constant names and values
- **_Generic (C11)**: Full parsing with AST storage for type associations
- **_Static_assert (C11)**: Support in structs and at file scope
- **C11 subset**: `_Alignof`, `_Alignas`, `_Generic`, `_Static_assert`, `_Noreturn` (the path to a call of such a function is cold), and anonymous record members
- **Declaration specifiers in any order**: `char const`, `int static`, `struct s const`, `T const` (C11 6.7p2)
- **Explicit rejection**: `_Atomic`, `_Thread_local`, and C23 attributes are diagnosed until their semantics/lowering exist
- **C23 typeof**: `typeof` and `typeof_unqual` type specifiers
- **C23 Literals**: Binary literals (`0b1010`) and digit separators (`1'000'000`)
- **Multiple Variable Declarations**: Full support for `int a, b, c;` with `AST_DECL_LIST` node
- **Cross-Standard Warnings**: Warnings when using features from newer standards in older modes
- **Organized Test Suite**: Tests organized by C standard (C89, C99, C11, C23, GNU) with cross-standard tests
- **Modular Code Generator**: Refactored `codegen.c` into `src/codegen/` with 5 modular files
- **Modular Build System**: Makefile split into `mk/` with separate config, rules, and test files
- **Stringification Operator (`#`)**: Full support for converting macro arguments to string literals
- **Variadic Macros (`__VA_ARGS__`)**: Correct expansion in nested macros with pre-expanded arguments
- **`__VA_OPT__` (C23)**: Conditional expansion based on presence of variadic arguments
- **String Literal Concatenation**: Adjacent string literals are concatenated by the parser
- **Token `raw_text` Field**: Tokens store original source text with quotes for preprocessor output
- **Token Pasting Operator (`##`)**: Full support for concatenating tokens in macros
- **Enum Constants in Switch Cases**: Case expressions with enum constants are now properly resolved
- **Switch Statement Codegen**: Fixed to process all statements between case labels (not just direct case statement)
- **Function-to-Pointer Assignment**: Functions can now be assigned to function pointer variables
- **Constant Memory Management**: Fixed double-free by collecting constants from all functions before cleanup
- **Block Terminator Detection**: `codegen_block_has_terminator()` now correctly detects if a block has a terminator instruction using `anvil_block_has_terminator()`, eliminating dead code after `return` statements
- **IR Dump Support**: `-dump-ir` flag generates ANVIL IR dump file (`.ir`) for debugging code generation
- **Debug-Friendly Optimization (-Og)**: New optimization level for minimal IR cleanup while preserving debuggability
- **ANVIL Verifier Integration**: `anvil_module_codegen()` now rejects invalid source IR before optimization and backend lowering
- **MachineIR Backend Path**: ARM64 now exercises the generic MachineIR/regalloc/spill pipeline and serves as the reference backend for migrating other targets
- **C Conversion Codegen**: Assignments, returns, initializers, fixed args, variadic args, comparisons, casts, `_Bool`, and `sizeof` now preserve target ANVIL types more accurately
- **Function Pointer Calls**: Function values are emitted as callable `ptr<func>` values, and indirect calls flow through the same ANVIL call builder as direct calls
- **Optimization handoff**: `-O` levels are forwarded to ANVIL's verified
  IR/MIR optimizer; MCC does not advertise source-AST passes.
- **Symbol-Based Variable Tracking**: Optimization passes use symbol pointers for unique variable identification, correctly handling shadowing in nested scopes
- **Compound Assignment Handling**: Propagation passes correctly invalidate variables on compound assignments (`+=`, `-=`, etc.)
