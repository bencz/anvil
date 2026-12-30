# MCC Parser Documentation

This document describes the parser component of MCC.

## Overview

The parser converts a stream of tokens into an Abstract Syntax Tree (AST). MCC uses a recursive descent parser, which is straightforward to implement and debug.

## File Organization

The parser is organized into modular files in `src/parser/`:

| File | Description |
|------|-------------|
| `parse_internal.h` | Internal header with structures, function declarations, and C standard feature checks |
| `parser.c` | Main module - public API, token operations, entry points |
| `parse_expr.c` | Expression parsing (primary, postfix, unary, binary, ternary, assignment) |
| `parse_stmt.c` | Statement parsing (if, while, for, switch, return, goto, labels) |
| `parse_type.c` | Type parsing (specifiers, qualifiers, struct/union/enum) |
| `parse_decl.c` | Declaration parsing (variables, functions, typedef, initializers) |

## Parsing Strategy

### Recursive Descent

Each grammar rule corresponds to a parsing function:

```c
/* In parse_decl.c */
mcc_ast_node_t *parse_declaration(mcc_parser_t *p);

/* In parse_stmt.c */
mcc_ast_node_t *parse_statement(mcc_parser_t *p);

/* In parse_expr.c */
mcc_ast_node_t *parse_expression(mcc_parser_t *p);

/* In parse_type.c */
mcc_type_t *parse_type_specifier(mcc_parser_t *p);
```

### Operator Precedence

Expressions are parsed using precedence climbing:

| Precedence | Operators | Associativity |
|------------|-----------|---------------|
| 15 | `,` | Left |
| 14 | `=` `+=` `-=` etc. | Right |
| 13 | `?:` | Right |
| 12 | `||` | Left |
| 11 | `&&` | Left |
| 10 | `|` | Left |
| 9 | `^` | Left |
| 8 | `&` | Left |
| 7 | `==` `!=` | Left |
| 6 | `<` `>` `<=` `>=` | Left |
| 5 | `<<` `>>` | Left |
| 4 | `+` `-` | Left |
| 3 | `*` `/` `%` | Left |
| 2 | Unary `!` `~` `-` `+` `*` `&` `++` `--` `sizeof` `(type)` | Right |
| 1 | Postfix `()` `[]` `.` `->` `++` `--` | Left |

## Parser API

### Data Structures

```c
/* Struct type registry */
typedef struct mcc_struct_entry {
    const char *tag;
    struct mcc_type *type;
    struct mcc_struct_entry *next;
} mcc_struct_entry_t;

/* Typedef registry (LIFO list; entries carry the block depth at which they
 * were registered, so block-scoped typedefs can be popped when a block closes) */
typedef struct mcc_typedef_entry {
    const char *name;
    struct mcc_type *type;
    int depth;                  /* 0 = file scope, >0 = nested block scope */
    struct mcc_typedef_entry *next;
} mcc_typedef_entry_t;

/* Parser state */
struct mcc_parser {
    mcc_context_t *ctx;
    mcc_preprocessor_t *pp;     /* Token source */
    mcc_token_t *current;       /* Current token */
    mcc_token_t *peek;          /* Lookahead token */
    struct mcc_symtab *symtab;  /* For typedef names */
    mcc_struct_entry_t *struct_types;  /* Struct/union type table */
    mcc_typedef_entry_t *typedefs;     /* Typedef table (LIFO) */
    int typedef_depth;          /* Current block depth */
    bool panic_mode;            /* Error recovery */
    int sync_depth;             /* Blocks and record bodies open (recovery) */
};
```

### Functions

```c
/* Create and destroy */
mcc_parser_t *mcc_parser_create(mcc_context_t *ctx, mcc_preprocessor_t *pp);
void mcc_parser_destroy(mcc_parser_t *parser);

/* Main entry point */
mcc_ast_node_t *mcc_parser_parse(mcc_parser_t *parser);

/* Granular entry points (useful for testing) */
mcc_ast_node_t *mcc_parser_parse_expression(mcc_parser_t *parser);
mcc_ast_node_t *mcc_parser_parse_statement(mcc_parser_t *parser);
mcc_ast_node_t *mcc_parser_parse_declaration(mcc_parser_t *parser);

/* Token operations */
mcc_token_t *mcc_parser_advance(mcc_parser_t *parser);
bool mcc_parser_check(mcc_parser_t *parser, mcc_token_type_t type);
bool mcc_parser_match(mcc_parser_t *parser, mcc_token_type_t type);
mcc_token_t *mcc_parser_expect(mcc_parser_t *parser, mcc_token_type_t type, const char *msg);

/* Error recovery */
void mcc_parser_synchronize(mcc_parser_t *parser);
```

## AST Node Types

### Declaration Nodes

```c
/* Translation unit - root of AST */
AST_TRANSLATION_UNIT {
    mcc_ast_node_t **decls;
    size_t num_decls;
}

/* Function declaration/definition */
AST_FUNC_DECL {
    const char *name;
    mcc_type_t *return_type;
    mcc_ast_node_t **params;    /* AST_PARAM_DECL nodes */
    size_t num_params;
    mcc_ast_node_t *body;       /* AST_COMPOUND_STMT or NULL */
    mcc_storage_class_t storage;
}

/* Typedef declaration */
AST_TYPEDEF_DECL {
    const char *name;
    mcc_type_t *type;
}

/* Note: Multiple typedef names are supported:
 *   typedef int INT, *PINT, **PPINT;
 * Each name is registered in the typedef registry.
 * Only the first name is stored in the AST node.
 * A typedef whose declarator is a function type (typedef int unary(int);)
 * names that type, never a function: the typedef storage class is checked
 * before the function declaration path.  A declaration through it
 * (unary f;) declares a function, and unary * is a function pointer; a
 * definition through it (unary f { ... }) is an error (C11 6.9.1p2).
 */

/* Variable declaration */
AST_VAR_DECL {
    const char *name;
    mcc_type_t *var_type;
    mcc_ast_node_t *init;       /* Initializer or NULL */
    mcc_storage_class_t storage;
}

/* Parameter declaration */
AST_PARAM_DECL {
    const char *name;           /* Can be NULL for prototypes */
    mcc_type_t *param_type;
}
```

### Statement Nodes

```c
/* Compound statement (block) */
AST_COMPOUND_STMT {
    mcc_ast_node_t **stmts;
    size_t num_stmts;
}

/* Expression statement */
AST_EXPR_STMT {
    mcc_ast_node_t *expr;
}

/* If statement */
AST_IF_STMT {
    mcc_ast_node_t *cond;
    mcc_ast_node_t *then_stmt;
    mcc_ast_node_t *else_stmt;  /* NULL if no else */
}

/* While statement */
AST_WHILE_STMT {
    mcc_ast_node_t *cond;
    mcc_ast_node_t *body;
}

/* For statement */
AST_FOR_STMT {
    mcc_ast_node_t *init;       /* Expression or declaration */
    mcc_ast_node_t *cond;
    mcc_ast_node_t *incr;
    mcc_ast_node_t *body;
}

/* Return statement */
AST_RETURN_STMT {
    mcc_ast_node_t *value;      /* NULL for void return */
}

/* Switch statement */
AST_SWITCH_STMT {
    mcc_ast_node_t *expr;
    mcc_ast_node_t *body;
}

/* Case label */
AST_CASE_STMT {
    mcc_ast_node_t *value;      /* Constant expression */
    mcc_ast_node_t *stmt;
}

/* Goto and label */
AST_GOTO_STMT { const char *label; }
AST_LABEL_STMT { const char *label; mcc_ast_node_t *stmt; }
```

### Expression Nodes

```c
/* Literals (suffixes use the same enums as tokens) */
AST_INT_LIT { uint64_t value; mcc_int_suffix_t suffix; }
AST_FLOAT_LIT { double value; mcc_float_suffix_t suffix; }
AST_CHAR_LIT { int value; }
AST_STRING_LIT { const char *value; size_t length; }

/* Identifier */
AST_IDENT_EXPR {
    const char *name;
    mcc_symbol_t *symbol;       /* Resolved by sema */
}

/* Binary expression */
AST_BINARY_EXPR {
    mcc_binop_t op;
    mcc_ast_node_t *lhs;
    mcc_ast_node_t *rhs;
}

/* Unary expression */
AST_UNARY_EXPR {
    mcc_unop_t op;
    mcc_ast_node_t *operand;
}

/* Ternary expression */
AST_TERNARY_EXPR {
    mcc_ast_node_t *cond;
    mcc_ast_node_t *then_expr;
    mcc_ast_node_t *else_expr;
}

/* Function call */
AST_CALL_EXPR {
    mcc_ast_node_t *func;
    mcc_ast_node_t **args;
    size_t num_args;
}

/* Array subscript */
AST_SUBSCRIPT_EXPR {
    mcc_ast_node_t *array;
    mcc_ast_node_t *index;
}

/* Member access (. and ->) */
AST_MEMBER_EXPR {
    mcc_ast_node_t *object;
    const char *member;
    bool is_arrow;              /* true for ->, false for . */
}

/* Type cast */
AST_CAST_EXPR {
    mcc_type_t *target_type;
    mcc_ast_node_t *expr;
}

/* Sizeof */
AST_SIZEOF_EXPR {
    mcc_type_t *type_arg;       /* sizeof(type) */
    mcc_ast_node_t *expr_arg;   /* sizeof expr */
}
```

## Binary Operators

```c
typedef enum {
    /* Arithmetic */
    BINOP_ADD, BINOP_SUB, BINOP_MUL, BINOP_DIV, BINOP_MOD,

    /* Comparison */
    BINOP_EQ, BINOP_NE, BINOP_LT, BINOP_GT, BINOP_LE, BINOP_GE,

    /* Logical */
    BINOP_AND,          /* && */
    BINOP_OR,           /* || */

    /* Bitwise */
    BINOP_BIT_AND,      /* & */
    BINOP_BIT_OR,       /* | */
    BINOP_BIT_XOR,      /* ^ */
    BINOP_LSHIFT, BINOP_RSHIFT,

    /* Assignment */
    BINOP_ASSIGN,
    BINOP_ADD_ASSIGN, BINOP_SUB_ASSIGN, BINOP_MUL_ASSIGN,
    BINOP_DIV_ASSIGN, BINOP_MOD_ASSIGN,
    BINOP_AND_ASSIGN, BINOP_OR_ASSIGN, BINOP_XOR_ASSIGN,
    BINOP_LSHIFT_ASSIGN, BINOP_RSHIFT_ASSIGN,

    BINOP_COUNT
} mcc_binop_t;
```

Note: `BINOP_AND`/`BINOP_OR` denote the **logical** `&&`/`||` operators; the bitwise
operators are `BINOP_BIT_AND`/`BINOP_BIT_OR`/`BINOP_BIT_XOR`. There is no `BINOP_COMMA`:
the comma operator has its own node, `AST_COMMA_EXPR`.

## Unary Operators

```c
typedef enum {
    UNOP_NEG,       /* -x */
    UNOP_POS,       /* +x */
    UNOP_NOT,       /* !x */
    UNOP_BIT_NOT,   /* ~x */
    UNOP_DEREF,     /* *x */
    UNOP_ADDR,      /* &x */
    UNOP_PRE_INC,   /* ++x */
    UNOP_PRE_DEC,   /* --x */
    UNOP_POST_INC,  /* x++ */
    UNOP_POST_DEC,  /* x-- */
    UNOP_COUNT
} mcc_unop_t;
```

## Type Parsing (`parse_type.c`)

Types are parsed by `parse_type_specifier()`:

```c
mcc_type_t *parse_type_specifier(mcc_parser_t *p)
{
    /* Parse qualifiers: const, volatile, restrict (C99) */
    /* Parse type specifiers: int, char, struct, _Bool (C99), etc. */
    /* Parse pointers: * */
    /* Return complete type */
}
```

### C Standard Feature Checks

The type parser checks for C standard features:

```c
/* C99: restrict qualifier */
if (!parse_has_restrict(p)) {
    mcc_warning_at(p->ctx, loc, "'restrict' is a C99 extension");
}

/* C99: _Bool type */
if (!parse_has_bool(p)) {
    mcc_warning_at(p->ctx, loc, "'_Bool' is a C99 extension");
}

/* C99: long long */
if (!parse_has_long_long(p)) {
    mcc_warning_at(p->ctx, loc, "'long long' is a C99 extension");
}
```

### Struct Parsing

Structs are handled specially to support forward references:

1. A reference (`struct node *p`) looks the tag up in `parser->struct_types`;
   an unknown tag registers a new incomplete type.
2. A definition completes the most recent incomplete type of its tag in place
   (one created by `struct node;` or by an earlier reference) and registers
   the tag before its body, so a reference inside the body (`struct node
   *next`) and one made before the definition name the same type.
3. A member's declarator is parsed by `parse_declarator`, as any
   declaration's (`int (*p)[2]`, `int (*(table[2]))(void)`, a function
   pointer member whose calls convert their arguments to the parameter
   types); only an unnamed bit-field (`int : 3`) has none. The parser then
   rejects a member of function type (and leaves it out, so the record lays
   out) and one of variably modified type (`mcc_type_is_variably_modified`: a
   runtime or `[*]` bound behind any pointers, arrays and function return
   types, each step through `mcc_type_derived_from`), and marks an array of
   unknown size its declarator built as flexible. `static` or a qualifier in
   array brackets is reported anywhere but the first brackets of a
   parameter's outermost derivation (`int a[static 3]`, `int (b)[const 2]`):
   `parameter_array` is set for a parameter's declarator and cleared by the
   first array or function suffix, by parentheses that hold a derivation of
   their own and by a record's body. An array of an array of unknown size is
   rejected where the array type is built (`mcc_type_array`).

```c
/* Definition: struct point { int x; int y; }; */
/* Reference: struct point *p; */
```

### C11: Anonymous Struct/Union Members

```c
struct outer {
    int a;
    struct { int x, y; };  /* C11 anonymous struct member */
};
```

## Error Recovery

The parser uses panic mode for error recovery:

1. On error, set `panic_mode = true` (`parse_expect` does it).
2. Skip tokens until a synchronization point (`parse_synchronize`): right
   after a `;`, or before a `}` (the enclosing block's or record's loop reads
   it; outside every block and record, counted by `sync_depth`, a `}` closes
   nothing and is skipped), a statement keyword (`if`, `while`, `return`, ...), a storage class or
   a type keyword.
3. Resume parsing.

A brace-enclosed list (an initializer, the enumerators) closes itself
(`parse_close_list`): after an error inside it, the tokens up to its own `}`
(nested lists balanced) are skipped and the `}` read, or the skip stops before
a `;` outside them, so synchronization never takes the list's `}` for the
enclosing block's or record's. Its missing `}` is reported only when no error
inside the list explains it. A typedef of a function type followed by a body
is reported once and the body read and dropped.

The loops that read a sequence (the translation unit's declarations, a
block's declarations and statements, a record's members) guarantee progress:
when one round consumed no token, the token cannot begin anything there (a
stray `}`, `)` or `]`), and `parse_skip_unconsumed` skips it and enters panic
mode, which each of the three loops then resolves. Without it, synchronization
right after a `;` would stop before the same token, and the loop would report
it again until the error limit (a block has none, so it would never end). A
run of stray tokens costs two errors, a run of `}` outside every block and
record (`}}}` at file scope) included. Inside a block or a record a `}` the run
reaches ends it, as C reads it: `) ] }` in a function body closes the body,
and what follows is read at file scope.
`make test-negative` fails a test reporting more errors than its bound (4,
or the `max-errors: N` its comment states), so a cascade is caught, and one
reporting fewer than the `min-errors: N` its comment states, so a test that
rejects several constructs fails when one of them is accepted.

## Usage Example

```c
mcc_context_t *ctx = mcc_context_create();
mcc_preprocessor_t *pp = mcc_preprocessor_create(ctx);
mcc_preprocessor_run(pp, "test.c");

mcc_parser_t *parser = mcc_parser_create(ctx, pp);
mcc_ast_node_t *ast = mcc_parser_parse(parser);

if (ast && ctx->error_count == 0) {
    /* AST is valid, proceed to semantic analysis */
}

mcc_parser_destroy(parser);
mcc_preprocessor_destroy(pp);
mcc_context_destroy(ctx);
```

## C Standard Feature Checks

The parser uses feature checks from `parse_internal.h` to validate C standard compliance:

### Feature Check Functions

```c
/* C99 features */
parse_has_mixed_decl(p)      /* Declarations mixed with statements */
parse_has_for_decl(p)        /* Declarations in for-loop init */
parse_has_vla(p)             /* Variable Length Arrays */
parse_has_designated_init(p) /* Designated initializers */
parse_has_compound_lit(p)    /* Compound literals (type){ ... } */
parse_has_long_long(p)       /* long long type */
parse_has_restrict(p)        /* restrict qualifier */
parse_has_inline(p)          /* inline function specifier */
parse_has_bool(p)            /* _Bool type */

/* C11 features */
parse_has_alignof(p)         /* _Alignof operator */
parse_has_static_assert(p)   /* _Static_assert */
parse_has_generic(p)         /* _Generic selection */
parse_has_noreturn(p)        /* _Noreturn specifier */
parse_has_atomic(p)          /* _Atomic qualifier */
parse_has_anonymous_struct(p)/* Anonymous struct/union members */

/* C23 features */
parse_has_nullptr(p)         /* nullptr constant */
parse_has_true_false(p)      /* true/false as keywords */
parse_has_bool_keyword(p)    /* bool as keyword (not _Bool) */
parse_has_constexpr(p)       /* constexpr specifier */
parse_has_typeof(p)          /* typeof operator */

/* GNU extensions */
parse_has_stmt_expr(p)       /* Statement expressions ({ ... }) */
parse_has_label_addr(p)      /* Labels as values (&&label) */
parse_has_case_range(p)      /* Case ranges (case 1 ... 5:) */
```

### Usage Example

```c
/* In parse_stmt.c - for loop with declaration */
if (parse_is_declaration_start(p)) {
    if (!parse_has_for_decl(p)) {
        mcc_warning_at(p->ctx, p->peek->location,
            "declaration in for loop initializer is a C99 extension");
    }
    init_decl = parse_declaration(p);
}
```

## New AST Node Types (C99+)

| Node Type | Standard | Description |
|-----------|----------|-------------|
| `AST_COMPOUND_LIT` | C99 | Compound literal `(type){ init }` |
| `AST_DESIGNATED_INIT` | C99 | Designated initializer `.field = value` |
| `AST_FIELD_DESIGNATOR` | C99 | Field designator in initializer |
| `AST_INDEX_DESIGNATOR` | C99 | Index designator in initializer |
| `AST_ALIGNOF_EXPR` | C11 | `_Alignof(type)` expression |
| `AST_STATIC_ASSERT` | C11 | `_Static_assert(expr, msg)` |
| `AST_GENERIC_EXPR` | C11 | `_Generic(expr, ...)` selection |
| `AST_NULL_PTR` | C23 | `nullptr` constant |
| `AST_STMT_EXPR` | GNU | Statement expression `({ ... })` |
| `AST_LABEL_ADDR` | GNU | Label address `&&label` |
| `AST_GOTO_EXPR` | GNU | Computed goto `goto *expr` |

## Complex Declarators

The parser supports full C declarator syntax including complex types:

```c
/* Pointer to array of 10 ints */
int (*arr)[10];

/* Pointer to function returning int */
int (*func)(int, int);

/* Pointer to array of 5 pointers to int */
int *(*parr)[5];

/* Function pointer as parameter */
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
```

Pointer prefixes are read without a limit (C11 5.2.4.1 asks for 12 and sets
none), each building its pointer as it is read.

A grouped declarator (`(*p)`, `(a[2])`, `(*(fp[3]))`, the abstract `([4])`)
holds derivations that apply to the type the suffixes after its `)` make of
the base type, which is read only afterwards. `parse_direct_declarator`
parses the inner declarator on a placeholder, a complete object type so
that an array of it can be formed, and `parse_rebuild_derivations` then makes
each inner derivation again on the real type: an array takes its element's
size and is checked by `mcc_type_array` (an array of functions is an error
there), and pointer and function derivations are copied. A function returning
an array or a function is reported, directly (`parse_function_suffix`) or
once the grouped derivations are rebuilt (`parse_check_return_type`).

The `parse_declarator()` function handles the "inside-out" nature of C declarators:

```c
typedef struct {
    mcc_type_t *type;       /* Complete type including declarator */
    const char *name;       /* Identifier name (NULL for abstract) */
} parse_declarator_result_t;

parse_declarator_result_t parse_declarator(mcc_parser_t *p, mcc_type_t *base_type, bool allow_abstract);
```

In a declaration with several declarators (`quad_t a, *p, b[2];`, `typedef T
A, *B;`, struct fields `int *p, *q, n;`), each one starts again from the
declaration specifiers' type (`parse_declaration_specifiers`), never from the
previous declarator's: an array or pointer typedef keeps its shape, and a
function pointer declarator does not carry into the next. Each declarator
makes its own declaration (`declarator_declaration`): a function's when its
type is a function type (`int n, f(int);`, `typedef int F(int); F f, g;`),
else an object's with the initializer after it; only a declaration's single
declarator takes a function body. The `*`s belong to
the declarators; `parse_type_specifier` (specifiers, then leading `*`s) serves
type names, and a parameter reads its specifiers (`parse_declaration_specifiers`)
and one declarator (`parse_parameter`).

The declaration specifiers come in any order (C11 6.7p2: `char const`,
`int static`, `struct s const`, `T const`): `parse_declaration_specifiers`
reads them in one loop, a named type (record, enum, typedef name, `typeof`,
`_Atomic(T)`) included, applies the qualifiers once the type is known, and
leaves the storage class, `inline`, `_Noreturn` and the strictest
`_Alignas` in `p->specs` (`mcc_decl_specs_t`). A declaration copies them
before its declarators, whose parameters read specifiers of their own.
Type names (`parse_type_specifier`) take none of them, parameters only
`register`; members take `_Alignas`, recorded per member and laid out by
`mcc_type_complete_struct` and by ANVIL (`anvil_type_struct_set_body_aligned`).
An object's `_Alignas` reaches `var_decl.alignment`: sema rejects one weaker
than the type's and an object whose alignment (its `_Alignas` or its type's)
exceeds what the target gives its storage (`max_stack_align`,
`max_static_align` of the type context, from `anvil_ctx_max_stack_alignment`
and `anvil_ctx_max_global_alignment`); codegen applies the rest
(`anvil_global_set_alignment`, `anvil_build_alloca_aligned`, and for a VLA
`anvil_build_alloca_dyn_aligned`). `_Alignas` is accepted in every mode, so the bundled
headers use it: `jmp_buf` on 16 bytes, or where that is less on
`__MCC_MAX_STATIC_ALIGNMENT__` (the most a static object takes, predefined
from ANVIL beside `__MCC_MAX_STACK_ALIGNMENT__`): 8 under HLASM.

The type-specifier keywords are counted and their multiset resolved once
(`basic_type_of`, C11 6.7.2p2): a repeated keyword (other than `long`) and
a combination the standard does not list (`short long`, `int char`,
`signed unsigned`) are errors, and `double long` is `long double`.

## _Generic Selection (C11)

The parser fully supports `_Generic` with proper AST storage:

```c
/* AST structure for _Generic */
struct {
    mcc_ast_node_t *controlling_expr;
    mcc_generic_assoc_t *associations;
    int num_associations;
    mcc_ast_node_t *default_expr;
} generic_expr;

/* Generic association */
typedef struct mcc_generic_assoc {
    mcc_type_t *type;          /* NULL for default */
    mcc_ast_node_t *expr;
    struct mcc_generic_assoc *next;
} mcc_generic_assoc_t;
```

Example usage:
```c
const char *name = _Generic(x, int: "int", float: "float", default: "other");
```

The selection itself is semantic analysis's (`sema_analyze_generic`,
SEMA.md); `mcc_ast_designated` gives the expression a selection designates,
through nested ones, wherever the selection stands for it (an lvalue, a
bit-field assigned through it, its address).

## C23 Attributes

MCC retains attribute AST structures for future work, but C23 attributes are
currently rejected because their semantic and lowering effects are not implemented:

### Attribute Structure

```c
typedef enum {
    MCC_ATTR_NONE = 0,
    MCC_ATTR_DEPRECATED,        /* [[deprecated]] or [[deprecated("msg")]] */
    MCC_ATTR_FALLTHROUGH,       /* [[fallthrough]] */
    MCC_ATTR_NODISCARD,         /* [[nodiscard]] or [[nodiscard("msg")]] */
    MCC_ATTR_MAYBE_UNUSED,      /* [[maybe_unused]] */
    MCC_ATTR_NORETURN,          /* [[noreturn]] */
    MCC_ATTR_UNSEQUENCED,       /* [[unsequenced]] */
    MCC_ATTR_REPRODUCIBLE,      /* [[reproducible]] */
    MCC_ATTR_UNKNOWN            /* Unknown attribute */
} mcc_attr_kind_t;

typedef struct mcc_attribute {
    mcc_attr_kind_t kind;
    const char *name;           /* Original attribute name */
    const char *message;        /* Optional message (for deprecated, nodiscard) */
    int alignment;              /* For aligned attribute */
    struct mcc_attribute *next;
} mcc_attribute_t;
```

### Parsing Attributes

Attributes are parsed by `parse_attributes()` in `parse_decl.c`, and the
statement and parameter positions skip one specifier with
`parse_skip_attribute_specifier()` (`parser.c`), its brackets balanced. The
lexer makes `[[` one token, since two left brackets appear nowhere else in
C, but `]` always one: `t[s[0]]` closes two subscripts, and an attribute
ends with two `]` tokens.

```c
/* Parse C23 attributes [[...]] and return attribute list */
static mcc_attribute_t *parse_attributes(mcc_parser_t *p);
```

Attributes are stored in declaration nodes:

```c
/* In func_decl */
mcc_attribute_t *attrs;  /* C23/GNU attributes */

/* In var_decl */
mcc_attribute_t *attrs;  /* C23/GNU attributes */
```

### Attribute Semantics

- `[[noreturn]]` sets `func_decl.is_noreturn = true`
- `[[deprecated("msg")]]` stores message in `attr->message`
- Unknown attributes are stored with `MCC_ATTR_UNKNOWN` kind

### Cross-Standard Warnings

When attributes are used in older standards:

```c
if (!parse_has_feature(p, MCC_FEAT_ATTR_SYNTAX)) {
    mcc_warning_at(p->ctx, p->peek->location,
        "attribute syntax [[...]] is a C23 feature");
}
```

## GNU Attributes

In the GNU modes (`MCC_FEAT_GNU_ATTR`), `__attribute__((...))` may stand
among a declaration's specifiers or after a function's declarator
(`parse_gnu_attributes`, `parse_type.c`). Of the attributes only `cold`,
`noreturn`, `pure`, `const` and `malloc` (also spelled `__cold__`,
`__noreturn__`, `__pure__`, `__const__` and `__malloc__`; `const` is the
keyword's token) are implemented: the first four set `is_cold`,
`is_noreturn`, `is_pure` and `is_const_call` in the declaration's
specifiers, which a function declaration takes (and an object, a member, a
parameter, a type name and a record refuse, as they refuse `_Noreturn`;
`mcc_function_specifier_name` names the one they found); `malloc` changes
nothing, as ANVIL has no fact for a fresh pointer. Any other attribute, or
one with arguments, is an error: a layout attribute such as `packed` needs
record metadata MCC does not have.

## Grammar Summary

```
translation_unit = { declaration }

declaration = attribute_list? function_decl | var_decl | struct_decl | typedef_decl
            | static_assert_decl  /* C11 */

attribute_list = { '[[' attribute { ',' attribute } ']]' }
attribute = IDENT [ '(' argument ')' ]

function_decl = type_spec declarator ( compound_stmt | ';' )

var_decl = type_spec declarator [ '=' initializer ] ';'

declarator = pointer? direct_declarator
direct_declarator = IDENT | '(' declarator ')' | direct_declarator '[' expr? ']' | direct_declarator '(' params ')'

initializer = assignment_expr | '{' initializer_list '}'
            | designator_list '=' initializer  /* C99 */

statement = compound_stmt | if_stmt | while_stmt | for_stmt | 
            return_stmt | expr_stmt | ...

compound_stmt = '{' { statement | declaration } '}'  /* C99: mixed decls */

for_stmt = 'for' '(' ( expr | declaration ) ';' expr ';' expr ')' stmt  /* C99: decl */

expression = assignment_expr { ',' assignment_expr }

assignment_expr = conditional_expr [ assign_op assignment_expr ]

conditional_expr = logical_or_expr [ '?' expr ':' conditional_expr ]

/* ... and so on for each precedence level */

primary_expr = IDENT | INT_LIT | FLOAT_LIT | STRING_LIT | '(' expr ')'
             | '(' type ')' '{' init_list '}'  /* C99: compound literal */
             | 'nullptr'                        /* C23 */
             | 'true' | 'false'                 /* C23 */
```

## Recent Fixes

### Function Parameter Names

`parse_function_suffix` now captures parameter names:

```c
/* In parse_type.c - parse_function_suffix() */
if (parse_check(p, TOK_IDENT)) {
    param_name = mcc_strdup(p->ctx, p->peek->text);
    parse_advance(p);
    /* Parse array brackets if present */
}
```

### Struct Completeness

Structs are now marked as complete after definition:

```c
/* In parse_type.c - parse_struct_or_union() */
stype->data.record.fields = fields;
stype->data.record.num_fields = num_fields;
stype->data.record.is_complete = true;  /* Added */
```

### Enum Type in AST

`AST_ENUM_DECL` now includes the enum type for accessing constants:

```c
/* In ast.h */
struct {
    const char *tag;
    mcc_ast_node_t **enumerators;
    size_t num_enumerators;
    bool is_definition;
    struct mcc_type *enum_type;  /* Added for accessing enum constants */
} enum_decl;
```

### AST_DECL_LIST in AST Dump

Multiple declarations are now properly displayed:

```c
/* In src/ast/ast_dump.c */
case AST_DECL_LIST:
    for (size_t i = 0; i < node->data.decl_list.num_decls; i++) {
        ast_dump_node(node->data.decl_list.decls[i], out, indent + 1);
    }
    break;
```

### Struct Type in AST

`AST_STRUCT_DECL` and `AST_UNION_DECL` now include the struct/union type for accessing fields:

```c
/* In ast.h */
struct {
    const char *tag;
    mcc_ast_node_t **fields;
    size_t num_fields;
    bool is_definition;
    struct mcc_type *struct_type;  /* Added for accessing struct fields */
} struct_decl;
```

### C23 Attribute Recognition in Declarations

`parse_is_declaration_start` now recognizes C23 attribute syntax `[[...]]` as the start of a declaration:

```c
/* In parse_type.c - parse_is_declaration_start() */
bool parse_is_declaration_start(mcc_parser_t *p)
{
    switch (p->peek->type) {
        /* ... storage class specifiers ... */
        
        /* C23: Attribute syntax [[...]] - could be start of declaration */
        case TOK_LBRACKET2:
            return true;
            
        default:
            return parse_is_type_start(p);
    }
}
```

Attribute token sequences are recognized only so MCC can reject them with a
specific diagnostic; no attribute is silently attached to a declaration.

### C23 Attributes Parsing

The parser recognizes these C23 spellings only to emit an explicit unsupported
feature error; they are not part of MCC's capability surface:

| Attribute | Description |
|-----------|-------------|
| `[[deprecated]]` | Mark as deprecated with optional message |
| `[[deprecated("msg")]]` | Deprecated with custom message |
| `[[nodiscard]]` | Warn if return value is discarded |
| `[[nodiscard("msg")]]` | Nodiscard with custom message |
| `[[maybe_unused]]` | Suppress unused warnings |
| `[[noreturn]]` | Function does not return |
| `[[fallthrough]]` | Intentional fallthrough in switch |
| `[[unsequenced]]` | C23 function attribute |
| `[[reproducible]]` | C23 function attribute |

GNU-style attributes, including `packed` and `aligned`, are likewise rejected
until their semantics are represented in layout and IR.

Attributes are stored in the AST node:

```c
/* In func_decl and var_decl */
mcc_attribute_t *attrs;  /* Linked list of attributes */

/* Attribute structure */
typedef struct mcc_attribute {
    mcc_attr_kind_t kind;
    const char *name;
    const char *message;    /* For deprecated/nodiscard */
    int alignment;          /* For aligned */
    struct mcc_attribute *next;
} mcc_attribute_t;
```
