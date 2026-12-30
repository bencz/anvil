# MCC C mode and capability matrix

`-std=` selects syntax and feature gates; it is not a claim of complete ISO or
GNU conformance. This file and `src/c_std.c` are the authoritative capability
surface. A feature is listed as supported only when parsing, semantic analysis,
ANVIL IR lowering and a regression exist.

| Mode | Implemented surface beyond the previous mode |
|---|---|
| `c89`, `c90` | MCC baseline declarations, expressions, control flow, records, pointers, arrays and core preprocessing |
| `c99` | Selected tested features including `long long`, `_Bool`, mixed/for declarations, VLAs, line comments and variadic macros |
| `c11`, `c17` | `_Alignof`, `_Alignas` (members, objects of every storage duration), `_Static_assert` with a message, `_Generic`, anonymous struct/union members, `_Noreturn` (a call of such a function makes its path cold); `<stdalign.h>` and the `static_assert` macro of `<assert.h>` |
| `c23` | `nullptr`, `typeof`, `typeof_unqual`, `bool`/`true`/`false`, `alignas`/`alignof`/`static_assert` as keywords, `static_assert` without a message, binary literals, digit separators, `#elifdef`, `#elifndef`, `__VA_OPT__` |
| `gnu89`, `gnu99`, `gnu11` | `typeof`, statement expressions, case ranges, zero-length arrays (an ISO mode rejects `T[0]`), line comments and the `cold`, `noreturn`, `pure`, `const` and `malloc` function attributes on top of the corresponding subset |

Before C23, `bool`, `true`, `false`, `alignas`, `alignof`, `static_assert` and
`thread_local` are ordinary identifiers, without a diagnostic: the standard
headers define them as macros. `<assert.h>` defines `assert` anew from
`NDEBUG` at each inclusion and reports through the target's C library
(`anvil_target_assert.h`: glibc's `__assert_fail`, the UCRT's `_assert`,
Darwin's `__assert_rtn`).
Before C23 a function declared with `()` has no prototype: a call passes any
arguments, each after the default argument promotions, and `-g` describes its
type as unprototyped. C23's rule is `MCC_FEAT_EMPTY_PARAMS_VOID`: `()` declares
no parameters, as `(void)` does.

Source files are UTF-8 (a leading byte order mark is skipped; ill-formed
sequences are errors, warnings in literals). Extended characters in
identifiers, raw or as universal character names, follow each standard:
none in C89 and gnu89, C99 Annex D in C99 and gnu99, C11 Annex D in C11,
C17 and gnu11, XID_Start and XID_Continue in C23, with C23's Normalization
Form C rule a warning (LEXER.md, "Unicode").

Accepted aliases are `c2x`, `c18`, `gnu90`, `gnu9x` and `gnu1x`.

## Explicitly unsupported

The following are rejected or diagnosed, rather than parsed and discarded:

- C11 atomics and thread-local storage;
- an object aligned (by `_Alignas`, or by its type, a member's `_Alignas`
  raising a record's) beyond the target's largest alignment for its storage
  (`anvil_ctx_max_stack_alignment`, `anvil_ctx_max_global_alignment`: 16
  on the stack of x86-64, ARM64 and PowerPC, 8 for a global under HLASM), and `_Alignas` on a bit-field, a typedef, a
  parameter, a `register` object or a function (C11 6.7.5p2);
- type specifiers outside the combinations of C11 6.7.2p2 (`short long`,
  `int char`, a repeated `int`, `signed unsigned`);
- C99 complex and imaginary arithmetic;
- ABI-compatible `long double` (`double long` included);
- wide string literals (`L"..."`, `u"..."`, `U"..."`): no `wchar_t`,
  `char16_t` or `char32_t` arrays; `u8"..."` is an ordinary string;
- `max_align_t` in `<stddef.h>`: its alignment is that of `long double`,
  which MCC does not lower;
- `sizeof` on a VLA, an array of one (`int a[2][n]`) included (retaining the
  declaration-time evaluated bound is not implemented; MCC never reevaluates
  it with incorrect side effects);
- a function pointer member whose parameters take the enclosing struct by
  value (`struct S { int (*f)(struct S); }`): its type would be lowered while
  the struct's own layout is; a pointer parameter (`struct S *`) works;
- C23 `[[attributes]]`, `constexpr`, inferred `auto`, `char8_t`/`u8` character
  literals, `#embed` and message-less `static_assert`;
- `_Pragma`, `#include_next`, GNU attributes other than the function
  attributes `cold`, `noreturn`, `pure`, `const` and `malloc`, labels-as-values and computed `goto`.

`#pragma once` and `#pragma pack` (`()`, `(n)`, `(push[, name][, n])` and
`(pop[, name][, n])`, `n` 1, 2, 4, 8 or 16, the forms GCC and Microsoft's C
take, its arguments written as literals: a macro there is an error, where
Clang expands it) are implemented; bit-fields have each target's layout (CODEGEN.md,
"Records, bit-fields and `#pragma pack`"). Other `#pragma` directives are hard
errors because ignoring layout/ABI pragmas would silently miscompile the
program.
Unsupported constructs live in `tests/negative` and `make
test-negative` requires every one of them to fail with an error: a signal
exit (status 128 or more) counts as a failure of the test.

## Predefined macros

MCC defines `__STDC__`, the version appropriate to the selected mode and the
tested builtin macros. C11-or-newer modes define `__STDC_NO_ATOMICS__=1`,
`__STDC_NO_COMPLEX__=1` and `__STDC_NO_THREADS__=1`; MCC does not advertise
UTF-16/UTF-32 execution character support.

## Why modes are subsets

The sample is primarily an end-to-end stress frontend for ANVIL. Features are
added vertically. Syntax-only token skipping, ignored qualifiers and metadata
that never reaches IR are not considered implementations.
