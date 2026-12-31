# MCC Preprocessor Documentation

This document describes the preprocessor component of MCC.

## Overview

The preprocessor handles all `#` directives before the source code is parsed. It performs:
- Macro definition and expansion
- Conditional compilation
- File inclusion
- Line control

The preprocessor is **C standard aware** and enables/disables features based on the selected standard (C89, C99, C11, C23, GNU extensions).

## Source File Organization

The preprocessor is organized into modular source files in `src/preprocessor/`:

| File | Description |
|------|-------------|
| `pp_internal.h` | Internal header with constants and function declarations |
| `preprocessor.c` | Main module - public API, preprocessing loop, token emission |
| `pp_macro.c` | Macro table (`#define`/`#undef`), lookup, stringify, predefined macros |
| `pp_expand.c` | Macro expansion engine (argument collection, substitution, hide-set rescanning) |
| `pp_expr.c` | Preprocessor expression evaluation (`#if` expressions) |
| `pp_directive.c` | Directive dispatch (`#if`, `#ifdef`, `#elif`, `#else`, `#endif`, etc.) |
| `pp_include.c` | Include file processing, include stack, and `#pragma once` |

The public `mcc_macro_t`, `mcc_include_file_t`, `mcc_cond_stack_t` and
`mcc_preprocessor_t` structures live in `include/preprocessor.h`.

## Supported Directives

### Standard Directives (C89+)

| Directive | Description |
|-----------|-------------|
| `#define` | Define a macro |
| `#undef` | Undefine a macro |
| `#include` | Include a file |
| `#if` | Conditional compilation |
| `#ifdef` | If macro is defined |
| `#ifndef` | If macro is not defined |
| `#elif` | Else if |
| `#else` | Else branch |
| `#endif` | End conditional |
| `#error` | Generate error message |
| `#line` | Set line number (and optional filename) |
| `#pragma` | Implementation-defined behavior (`once` and `pack` are recognized; others are errors) |

### C99+ Directives

| Directive | Description | Standard |
|-----------|-------------|----------|
| `_Pragma()` | Unsupported: diagnosed and rejected (never silently dropped) | none |
| Variadic macros | `__VA_ARGS__` | C99 |
| `__has_include` | Usable in `#if`/`#elif` expressions to probe the include path | C23/GNU |

### C23 Directives

| Directive | Description | Standard |
|-----------|-------------|----------|
| `#elifdef` | Else if defined | C23 |
| `#elifndef` | Else if not defined | C23 |
| `__VA_OPT__` | Optional variadic expansion | C23 |

### GNU Extensions

| Directive | Description |
|-----------|-------------|
| `#warning` | Generate warning message |
| `#include_next` | Include next file in search path |

## Macro Definition

### Object-like Macros

```c
#define NAME replacement-text

/* Examples */
#define VERSION 100
#define PI 3.14159
#define EMPTY
```

### Function-like Macros

```c
#define NAME(params) replacement-text

/* Examples */
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define SQUARE(x) ((x) * (x))
#define DEBUG_PRINT(fmt, ...) printf(fmt, __VA_ARGS__)
```

**Important:** No space between macro name and `(` for function-like macros.

### Macro Expansion

Macros are expanded by re-scanning, so a macro body that names other macros is
expanded too:

```c
#define A 1
#define B A + 1
#define C B + 1

int x = C;  /* Expands to: int x = 1 + 1 + 1; */
```

The expansion engine lives in `pp_expand.c`. The entry point is
`pp_expand_tokens()` (and `pp_expand_and_emit()`, which also pulls in trailing
`(args)` from the lexer when an expansion yields a function-like macro name).
The algorithm follows the C standard "rescanning and further replacement"
model. See the **Macro Expansion Algorithm** section below for details, including
how self-referential and mutually-recursive macros are made to terminate via the
hide-set ("blue paint") rule.

### Predefined Macros

| Macro | Description |
|-------|-------------|
| `__FILE__` | Current filename (string); expanded by `pp_predefined_token` |
| `__LINE__` | Current line number (integer); expanded by `pp_predefined_token` |
| `__DATE__` | Preprocessing date, e.g. `"Jun 22 2026"` (string) |
| `__TIME__` | Preprocessing time, e.g. `"23:31:00"` (string) |
| `__MCC__` | Always `1` (compiler identification) |
| `__MCC_VERSION_MAJOR__` | MCC major version number |
| `__MCC_VERSION_MINOR__` | MCC minor version number |

`__DATE__`, `__TIME__`, `__MCC__`, `__MCC_VERSION_*__` and the standard-driven
macros (`__STDC__`, `__STDC_VERSION__`, `__STDC_HOSTED__`, `__GNUC__`, …) are
registered by `pp_define_standard_macros()` in `pp_macro.c`; the exact set
depends on the selected standard (see *Standard-Specific Predefined Macros*).
`__FILE__` and `__LINE__` are not stored in the macro table; they are
substituted on the fly by `pp_predefined_token` so each use reflects the current
location: in the source text (`pp_process_token`), in `#if` (through
`pp_expand_tokens`) and in a macro's replacement or argument (`expand_token_list`), where they name
the line of the outermost invocation (`expansion_location`; for an invocation
spanning lines the standard leaves the line unspecified, and GCC takes an
argument's own). `#line N` and `#line N "name"` make the next line N (and the
file name `name`); N is a digit sequence (with digit separators, a warning
before C23 as in constants) read in decimal (`010` is ten) from 1 to
2147483647 (C11 6.10.4p3), otherwise an error (0 included, which the
standard leaves undefined), and `name` a character string literal without an
encoding prefix. The operands are macro-replaced first (6.10.4p5: `#line L`
with `L` defined as `20`; an error the operands or their replacement report,
such as `#line 5 "a` unterminated, ends the directive, a warning that
`-Werror` counts as an error does not); a token after them is a warning. The
line count stays at 2147483647 past the last line `#line` can name.
`pp_read_line` collects a directive's tokens for `#line` and `#if`.

## Conditional Compilation

### #ifdef / #ifndef

```c
#define DEBUG

#ifdef DEBUG
    /* Compiled when DEBUG is defined */
#endif

#ifndef RELEASE
    /* Compiled when RELEASE is NOT defined */
#endif
```

### #if / #elif / #else

```c
#define PLATFORM 1

#if PLATFORM == 0
    /* Windows */
#elif PLATFORM == 1
    /* Linux */
#elif PLATFORM == 2
    /* macOS */
#else
    /* Unknown */
#endif
```

### Conditional Expressions

The preprocessor supports these operators in `#if` expressions:

| Operator | Description |
|----------|-------------|
| `+` `-` `*` `/` `%` | Arithmetic |
| `==` `!=` `<` `>` `<=` `>=` | Comparison |
| `&&` `||` `!` | Logical |
| `&` `|` `^` `~` `<<` `>>` | Bitwise |
| `?:` | Ternary conditional |
| `defined(NAME)` / `defined NAME` | Check if macro is defined |
| `__has_include("h")` / `__has_include(<h>)` | 1 if the header is found on the search path |
| `(` `)` | Grouping |

Unexpanded identifiers in a `#if` expression evaluate to `0` (per the C
standard). The evaluator is in `pp_expr.c` (`pp_eval_expr` → ternary →
logical → bitwise → equality → relational → shift → additive →
multiplicative → unary → primary).

```c
#define A 5
#define B 3

#if A + B > 7
    /* True: 5 + 3 = 8 > 7 */
#endif

#if defined(A) && !defined(C)
    /* True: A is defined, C is not */
#endif
```

## File Inclusion

### Local Files

```c
#include "myheader.h"
```

Search order:
1. Directory of the current file
2. Include paths specified with `-I`

### System Files

```c
#include <stdio.h>
```

Search order:
1. Include paths specified with `-I`
2. Standard system directories

### Include Guards

```c
#ifndef MYHEADER_H
#define MYHEADER_H

/* Header contents */

#endif /* MYHEADER_H */
```

## Preprocessor API

### Data Structures

These structures are declared in `include/preprocessor.h`.

```c
/* Macro parameter */
typedef struct mcc_macro_param {
    const char *name;
    struct mcc_macro_param *next;
} mcc_macro_param_t;

/* Macro definition */
struct mcc_macro {
    const char *name;
    bool is_function_like;      /* true if macro has parameters */
    bool is_variadic;           /* true if last param is ... */
    mcc_macro_param_t *params;  /* Parameter list */
    int num_params;
    mcc_token_t *body;          /* Replacement token list */
    mcc_location_t def_loc;     /* Where macro was defined */
    struct mcc_macro *next;     /* Hash chain */
};

/* Include file stack entry */
typedef struct mcc_include_file {
    const char *filename;
    const char *content;
    const char *pos;            /* Current position in content */
    int line;
    int column;
    bool at_bol;                /* Was at beginning of line */
    struct mcc_include_file *next;
} mcc_include_file_t;

/* Conditional stack entry */
typedef struct mcc_cond_stack {
    bool condition;             /* Current branch active? */
    bool has_else;              /* #else seen? */
    bool any_true;              /* Any branch taken? */
    mcc_location_t location;
    struct mcc_cond_stack *next;
} mcc_cond_stack_t;

/* Preprocessor state */
struct mcc_preprocessor {
    mcc_context_t *ctx;
    mcc_lexer_t *lexer;

    mcc_macro_t **macros;       /* Hash table */
    size_t macro_table_size;

    mcc_include_file_t *include_stack;
    int include_depth;

    mcc_cond_stack_t *cond_stack;
    bool skip_mode;

    const char **include_paths;
    size_t num_include_paths;

    mcc_token_t *output_head;
    mcc_token_t *output_tail;
    mcc_token_t *current;

    /* The invocation being expanded: where __LINE__ in it stands */
    mcc_location_t expansion_location;

    /* has_space carried onto the next emitted token */
    bool next_has_space;
    bool use_next_has_space;

    /* #pragma once: canonicalised paths already included once */
    const char **pragma_once_files;
    size_t num_pragma_once;
    size_t cap_pragma_once;
};
```

> Note: the recursion-prevention hide set used by the expander
> (`pp_expand.c`) is **not** stored in `mcc_preprocessor_t`. It is attached to
> tokens during expansion via a parallel `pp_token_info_t` list (see *Macro
> Expansion Algorithm*).

### Functions

```c
/* Create and destroy */
mcc_preprocessor_t *mcc_preprocessor_create(mcc_context_t *ctx);
void mcc_preprocessor_destroy(mcc_preprocessor_t *pp);

/* Configuration */
void mcc_preprocessor_add_include_path(mcc_preprocessor_t *pp, const char *path);
void mcc_preprocessor_define(mcc_preprocessor_t *pp, const char *name, const char *value);
void mcc_preprocessor_undef(mcc_preprocessor_t *pp, const char *name);

/* Processing */
mcc_token_t *mcc_preprocessor_run(mcc_preprocessor_t *pp, const char *filename);
mcc_token_t *mcc_preprocessor_run_string(mcc_preprocessor_t *pp, 
                                          const char *source, const char *filename);

/* Token access */
mcc_token_t *mcc_preprocessor_next(mcc_preprocessor_t *pp);
mcc_token_t *mcc_preprocessor_peek(mcc_preprocessor_t *pp);

/* Query */
mcc_macro_t *mcc_preprocessor_lookup_macro(mcc_preprocessor_t *pp, const char *name);
bool mcc_preprocessor_is_defined(mcc_preprocessor_t *pp, const char *name);

/* Predefined macros (call after configuration, before run) */
void mcc_preprocessor_define_builtins(mcc_preprocessor_t *pp);
```

## Implementation Details

### Macro Table

Macros are stored in a hash table (`PP_MACRO_TABLE_SIZE` = 1024 buckets,
chained) for near-O(1) lookup. The hash and lookup live in `pp_macro.c`:

```c
unsigned pp_hash_string(const char *s)
{
    unsigned h = 0;
    while (*s) {
        h = h * 31 + (unsigned char)*s++;
    }
    return h;
}

mcc_macro_t *pp_lookup_macro(mcc_preprocessor_t *pp, const char *name)
{
    unsigned h = pp_hash_string(name) % pp->macro_table_size;
    for (mcc_macro_t *m = pp->macros[h]; m; m = m->next) {
        if (strcmp(m->name, name) == 0) {
            return m;
        }
    }
    return NULL;
}
```

`#undef` removes the matching entry from its bucket chain; an identical
`#define` redefinition (the same parameters, the same tokens by spelling, a
digraph's or a literal's prefix included, and white space between the same
tokens, its amount aside) is silent (an identifier compares by its name, a
universal character name as the character it names, as clang does; gcc
compares the two spellings), while a conflicting one warns at its
name (`Macro '%s' redefined`).

### Conditional Compilation Stack

Nested conditionals are handled with a stack:

```c
static void pp_push_cond(mcc_preprocessor_t *pp, bool condition, mcc_location_t loc)
{
    mcc_cond_stack_t *cond = mcc_alloc(pp->ctx, sizeof(mcc_cond_stack_t));
    cond->condition = condition;
    cond->any_true = condition;
    cond->has_else = false;
    cond->location = loc;
    cond->next = pp->cond_stack;
    pp->cond_stack = cond;
    
    /* Update skip mode */
    pp->skip_mode = !condition;
    for (mcc_cond_stack_t *c = cond->next; c; c = c->next) {
        if (!c->condition) {
            pp->skip_mode = true;
            break;
        }
    }
}
```

### Include File Handling

When processing `#include`:

1. Find and open the file
2. Push current lexer state onto include stack
3. Initialize lexer with new file
4. Continue processing
5. On EOF, pop include stack and restore previous state

```c
static void pp_process_include(mcc_preprocessor_t *pp)
{
    /* Parse filename */
    /* ... */
    
    /* Check include depth */
    if (pp->include_depth >= MCC_MAX_INCLUDE_DEPTH) {
        mcc_error(pp->ctx, "Include depth limit exceeded");
        return;
    }
    
    /* Save current state */
    mcc_include_file_t *inc = mcc_alloc(pp->ctx, sizeof(mcc_include_file_t));
    inc->filename = pp->lexer->filename;
    inc->content = pp->lexer->source;
    inc->pos = pp->lexer->source + pp->lexer->pos;
    inc->line = pp->lexer->line;
    inc->column = pp->lexer->column;
    inc->next = pp->include_stack;
    pp->include_stack = inc;
    pp->include_depth++;
    
    /* Initialize lexer with new file */
    mcc_lexer_init_string(pp->lexer, content, path);
}
```

### Expression Evaluation

`pp_eval_expr` reads the `#if`/`#elif` line, resolves `defined`,
`__has_include` and `__has_c_attribute` (before expansion, C11 6.10.1p4),
expands the macros with the same expander as the text (`pp_expand_tokens`,
`__LINE__` there the directive's line), and evaluates the tokens with a
recursive descent over a cursor (`pp_cond_t`):

```c
int64_t pp_eval_expr(mcc_preprocessor_t *pp);       /* 0 or 1 */
static pp_value_t pp_eval_primary(pp_cond_t *c);    /* literal, unary, ( ) */
static pp_value_t pp_eval_multiplicative(pp_cond_t *c);
/* ... one per precedence level, down to pp_eval_ternary */
```

Values are `intmax_t` or `uintmax_t` (`pp_value_t`: 64 bits and the
signedness, the usual arithmetic conversions between two operands, a shift
taking its left operand's type); signed operations wrap instead of
overflowing in the compiler. An identifier the expansion leaves is 0, `true`
1 in C23; a character constant has the value it has in code
(`mcc_char_constant_value`). The operand `&&`, `||` or `?:` does not
evaluate is still parsed (a syntax error there is reported) with its semantic
errors silenced (a division by zero), and a token left after the expression is
an error. A group inside a skipped group takes none of its
branches, its `#elif` never evaluated (`any_true` set when it is pushed).
The lexer reports nothing while a group is skipped (`lexer->quiet` follows
`skip_mode`); an `#elif` (or `#elifdef`, `#elifndef`) that decides reads its
operands with the lexer reporting again. `#line` reports the errors its
operands carry. An expression holding a token that carries a lexer error (a
stray character, `1\u00e9`: docs/LEXER.md, "Error Recovery") reports it and
is false, unevaluated.

## Macro Expansion Algorithm

The macro expander in `pp_expand.c` implements the C standard "rescanning and
further replacement" algorithm. The public entry point is:

```c
mcc_token_t *pp_expand_tokens(mcc_preprocessor_t *pp, mcc_token_t *tokens);
```

### Pipeline

`expand_token_list()` scans a token list left to right. When it finds an
identifier that names a macro (and is not blocked by the hide set, see below),
it calls `expand_macro_invocation()`, which:

1. **Collects arguments** (function-like only) with `collect_arguments()`,
   matching parentheses and splitting on top-level commas. Empty object-like
   macros between the name and `(` are skipped so they can vanish before the
   call is recognized.
2. **Expands each argument** by recursively running `expand_token_list()` on it
   (used for ordinary parameter substitution, but *not* for operands of `#` or
   `##`, which use the raw argument).
3. **Substitutes** parameters into the body via `substitute()`, which also
   handles `#` (stringize, `pp_stringify_tokens`), `##` (paste,
   `paste_tokens` re-lexes the concatenated spelling), `__VA_ARGS__`, and
   `__VA_OPT__`.
4. **Concatenates** the substituted body with the tokens following the
   invocation and **rescans** the whole thing, so newly exposed macro names get
   expanded.

`pp_expand_and_emit()` wraps `pp_expand_tokens()` and additionally pulls a
trailing `(args)` from the lexer when the expansion ends with a function-like
macro name that has not yet seen its arguments.

### Recursion control: the hide set ("blue paint")

To make self-referential and mutually-recursive macros terminate, the expander
implements the C standard hide-set rule. Because `mcc_token_t` cannot carry
extra fields, a parallel list of `pp_token_info_t` pairs each token with a
`pp_hide_set_t` (a small dynamic array of macro names):

```c
typedef struct pp_token_info {
    mcc_token_t *token;
    pp_hide_set_t *hide_set;   /* macros that must NOT be re-expanded here */
    struct pp_token_info *next;
} pp_token_info_t;
```

When `expand_macro_invocation()` expands a macro, it builds

```
new_hs = (invocation token's hide set) ∪ { macro name }
```

and **paints every substituted body token with `new_hs`** by passing it to
`token_list_to_info_list(pp, substituted, new_hs)`. During the rescan,
`expand_token_list()` refuses to expand any identifier whose name is already in
its token's hide set (`hide_set_contains(cur->hide_set, tok->text)`).

> Earlier revisions passed `NULL` instead of `new_hs` when converting the
> substituted body, so the hide set was lost on rescan and self-referential
> macros recursed forever (stack overflow / crash). Propagating `new_hs` is the
> fix that gives correct, terminating behavior.

This produces the standard semantics:

```c
#define x (4 + x)
x                 /* -> (4 + x): inner x is painted, not re-expanded */

#define FOO FOO
FOO               /* -> FOO */

#define A B
#define B A
A                 /* -> A: mutual recursion terminates */
B                 /* -> B */
```

### Depth guard

As a belt-and-suspenders backstop, `expand_token_list()` and
`expand_macro_invocation()` thread a `depth` counter bounded by
`PP_MAX_EXPAND_DEPTH` (256, defined in `pp_internal.h`). If expansion exceeds
that depth, the preprocessor emits a diagnostic
(`Macro expansion exceeded maximum depth (...); possible recursive macro`) and
stops expanding rather than recursing without limit. In correct programs the
hide set alone is sufficient; the depth bound only triggers on pathological or
deeply nested input.

## Usage Example

```c
mcc_context_t *ctx = mcc_context_create();
mcc_preprocessor_t *pp = mcc_preprocessor_create(ctx);

/* Add include paths */
mcc_preprocessor_add_include_path(pp, "includes");
mcc_preprocessor_add_include_path(pp, "/usr/include");

/* Define macros from command line */
mcc_preprocessor_define(pp, "DEBUG", "1");
mcc_preprocessor_define(pp, "VERSION", "100");

/* Process file */
mcc_token_t *tokens = mcc_preprocessor_run(pp, "input.c");

/* Iterate tokens */
for (mcc_token_t *tok = tokens; tok->type != TOK_EOF; tok = tok->next) {
    printf("%s ", tok->text);
}

mcc_preprocessor_destroy(pp);
mcc_context_destroy(ctx);
```

## Preprocess-Only Mode (`-E`)

The `-E` command-line flag (`mcc -E file.c`) runs only the preprocessor and
prints the resulting token stream instead of compiling. It is driven by
`ctx->options.preprocess_only` (set from `-E` in `src/main.c`):

- A `/* File: <name> */` header is emitted, followed by the preprocessed tokens
  (using `mcc_token_to_string`, with a leading space when `tok->has_space` is
  set and a line break before a token that starts a source line,
  `tok->at_bol`), then a trailing newline. What replaces a token that started
  a line (a macro's expansion, `__LINE__`, `__FILE__`) follows the previous
  line after a space (`pp_space_before`), so no two tokens glue.
- Output goes to stdout, or to the file given with `-o` (opened in append mode
  so multiple inputs accumulate).
- In this mode the parser, semantic analysis, and code generation are skipped,
  and so is phase 7: the errors stray characters carry (reported by
  `pp_emit_token` otherwise) are not reported, as the tokens print as they
  were spelled.

## Error Handling

The preprocessor reports errors for:
- Unterminated conditional directives
- `#elif` or `#else` without `#if`
- Duplicate `#else`
- Unmatched `#endif`
- Missing filename after `#include`
- File not found
- Macro redefinition (warning)
- Invalid preprocessor expression

## C Standard Feature Checks

The preprocessor checks C standard features before enabling certain functionality:

```c
/* In pp_internal.h - helper functions for feature checks */
static inline bool pp_has_variadic_macros(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_VARIADIC);
}

static inline bool pp_has_line_comments(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_LINE_COMMENT);
}

static inline bool pp_has_elifdef(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_ELIFDEF);
}
```

### Feature-Dependent Behavior

| Feature | C89 | C99 | C11 | C23 | GNU |
|---------|-----|-----|-----|-----|-----|
| `#` (stringification) | yes | yes | yes | yes | yes |
| `##` (token pasting) | yes | yes | yes | yes | yes |
| `__VA_ARGS__` | no | yes | yes | yes | yes |
| `_Pragma()` | no | no | no | no | no |
| `#elifdef` | no | no | no | yes | no |
| `#elifndef` | no | no | no | yes | no |
| `__VA_OPT__` | no | no | no | yes | no |
| `#warning` | no | no | no | no | yes |
| `#include_next` | no | no | no | no | yes |
| `//` comments | no | yes | yes | yes | yes |

Legend: yes = supported, no = not available

### Standard-Specific Predefined Macros

The preprocessor automatically defines macros based on the selected standard:

```c
/* C89/C90 */
__STDC__        /* 1 */

/* C99 */
__STDC__            /* 1 */
__STDC_VERSION__    /* 199901L */
__STDC_HOSTED__     /* 1 */

/* C11 */
__STDC__            /* 1 */
__STDC_VERSION__    /* 201112L */
__STDC_HOSTED__     /* 1 */

/* C17 */
__STDC__            /* 1 */
__STDC_VERSION__    /* 201710L */
__STDC_HOSTED__     /* 1 */

/* C23 */
__STDC__            /* 1 */
__STDC_VERSION__    /* 202311L */
__STDC_HOSTED__     /* 1 */

/* GNU modes add */
__GNUC__            /* 4 */
__GNUC_MINOR__      /* 0 */
```

The exact table is defined in `src/c_std.c`
(`mcc_c_std_get_predefined_macros`). MCC always additionally defines `__MCC__`,
`__MCC_VERSION_MAJOR__`, `__MCC_VERSION_MINOR__`, `__DATE__`, and `__TIME__`.

Each target adds the macros GCC and Clang predefine for it (`src/target.c`:
the architecture, data model and byte order, `mcc_target_macro_t`), and the
ones GCC predefines for the CPU model `-mcpu=` selects, with its
`+feature`/`+nofeature` changes (`mcc_cpu_macro_t`, read from the target's
ANVIL context, `mcc_target_context`). On m68k these are `__mc68010__`,
`__mc68020__`, `__mc68030__`, `__mc68040__`, `__mc68060__`, `__mc68332__`
and `__mcpu32__` (with their forms without the trailing underscores), the
ColdFire ISA names (`__mcfisaa__`, `__mcfisaaplus__`, `__mcfisab__`,
`__mcfv2__`, `__mcfv4e__`), `__HAVE_68881__` for a 680x0 FPU, and
`__mcoldfire__`, `__mcffpu__` and `__mcfhwdiv__` on ColdFire: glibc's
`fenv.h`, `fpu_control.h` and `sys/ucontext.h` read them.

## Stringification Operator (`#`)

The `#` operator converts a macro argument to a string literal (C89+):

```c
#define STRINGIFY(x) #x
#define TOSTRING(x) STRINGIFY(x)

#define VERSION 100

const char *s1 = STRINGIFY(hello);      /* "hello" */
const char *s2 = TOSTRING(VERSION);     /* "100" */

/* With __VA_ARGS__ (C99+) */
#define DEBUG_VAR(var) printf(#var " = %d\n", var)
DEBUG_VAR(count);  /* printf("count" " = %d\n", count); */
```

### Stringification Rules

1. Leading and trailing whitespace is removed
2. Internal whitespace is preserved as single spaces
3. String literals and character constants are escaped
4. Each token keeps its spelling: an identifier written with a universal
   character name gives `"\u00e1gua"`, a stray character (`TOK_OTHER`) its
   bytes, with no error
5. The literal's value is its spelling read by the lexer's string literal
   rule, as `-E` output is read: `#x` of `\n` is `"\n"`, a new line, of
   `a\x41` `"aA"`, of `\u00e1gua` the UTF-8 characters; its escapes warn
   as a literal's do (`\q`), at the argument's first token
6. A final backslash would escape the closing quote (undefined, C11
   6.10.3.2p2): it is dropped with a warning, as clang does (`#x` of `\`
   is `""`; gcc counts the backslash tokens apart, keeping `\ \`)

## Variadic Macros (C99+)

### Basic `__VA_ARGS__`

```c
#define LOG(fmt, ...) printf(fmt, __VA_ARGS__)
#define DEBUG(...) fprintf(stderr, __VA_ARGS__)

LOG("Value: %d\n", 42);     /* printf("Value: %d\n", 42) */
DEBUG("Error: %s\n", msg);  /* fprintf(stderr, "Error: %s\n", msg) */
```

### Nested Variadic Macros

```c
#define INNER(level, fmt, ...) printf("[%s] " fmt "\n", level, __VA_ARGS__)
#define DEBUG(fmt, ...) INNER("DEBUG", fmt, __VA_ARGS__)
#define INFO(fmt, ...)  INNER("INFO", fmt, __VA_ARGS__)

DEBUG("x = %d", 42);  /* printf("[DEBUG] " "x = %d" "\n", "DEBUG", 42) */
```

### `__VA_OPT__` (C23)

The `__VA_OPT__` operator conditionally expands content only when variadic arguments are present:

```c
#define LOG(fmt, ...) printf(fmt __VA_OPT__(,) __VA_ARGS__)
#define CALL(f, ...) f(__VA_OPT__(__VA_ARGS__))

LOG("no args");           /* printf("no args") */
LOG("x = %d", 42);        /* printf("x = %d", 42) */

CALL(func);               /* func() */
CALL(func, 1, 2);         /* func(1, 2) */
```

**Note:** `__VA_OPT__` requires `-std=c23` or later.

## Token Pasting Operator (`##`)

The `##` operator concatenates two tokens into a single token (C89+):

```c
#define PASTE(a, b) a ## b
#define MAKE_VAR(n) var_ ## n
#define MAKE_FUNC(name) func_ ## name

int PASTE(my, var) = 42;    /* int myvar = 42; */
int MAKE_VAR(1) = 1;        /* int var_1 = 1; */
void MAKE_FUNC(test)(void); /* void func_test(void); */

/* Creating identifiers from numbers */
#define CONCAT_NUM(a, b) a ## b
int x = CONCAT_NUM(12, 34); /* int x = 1234; */
```

### Token Pasting Rules

1. The `##` operator cannot appear at the beginning or end of a macro body
2. Both operands are converted to their spelling before concatenation
3. The result is re-lexed at the left operand's place, quietly (its characters had
   their warnings), and must be one preprocessing token the lexer reports no error
   for (a universal character name the paste forms, `\ ## u0041`): otherwise it is
   the error `pasting "x" and "@" does not give a valid preprocessing token`. A token
   it makes carries its own lexer error (a stray character) to phase 7
4. Whitespace around `##` is ignored

### Common Use Cases

```c
/* Generic data structure generation */
#define DECLARE_LIST(type) \
    typedef struct type ## _list { \
        type *data; \
        int size; \
    } type ## _list_t

DECLARE_LIST(int);   /* Creates int_list and int_list_t */

/* Function name generation */
#define TEST(name) void test_ ## name(void)
TEST(addition) { /* ... */ }  /* void test_addition(void) */
```

## Limitations

Current limitations of the MCC preprocessor:

1. **No computed includes**: `#include` with a macro-expanded filename is not
   supported (the filename must be a literal `"..."` or `<...>`).
2. **`_Pragma()` is rejected**: the operator is diagnosed because MCC cannot
   yet destringize and execute it; its semantics are never silently dropped.
3. **`#include_next` is rejected** until resumed include-path search is
   implemented.
4. **`defined` produced by a macro expansion** in `#if` (undefined behavior,
   C11 6.10.1p4) is diagnosed, not taken as the operator as GCC does.

`#pragma once` *is* supported (tracked by canonical path in
`pragma_once_files`); traditional include guards also work. `#pragma pack`
becomes a `TOK_PRAGMA_PACK` token where it stands (its action, value and
label in `literal.pack`, its text for `-E`); the parser applies it while
reading tokens (`parse_fetch`), keeping the stack of `push`ed values, and a
record takes the value in effect at its `{`.
