# MCC Code Generator Documentation

This document describes the code generator component of MCC.

## Overview

The code generator translates the MCC AST into ANVIL source IR. ANVIL then verifies the IR, runs the configured target-independent optimizer, and invokes the selected backend. This keeps MCC architecture-independent: target ABI details, MachineIR lowering, register allocation, spills, and final assembly emission live in ANVIL backends instead of in the C frontend.

## File Organization

The code generator is organized into modular files in `src/codegen/`:

| File | Description |
|------|-------------|
| `codegen_internal.h` | Internal header with structures and function declarations |
| `codegen.c` | Main module - public API, local/string/label/function management |
| `codegen_type.c` | Type conversion from MCC types to ANVIL types, records included |
| `codegen_bitfield.c` | Assignable places and bit-field reads and writes |
| `codegen_expr.c` | Expression code generation (literals, operators, calls, casts) |
| `codegen_stmt.c` | Statement code generation (if, while, for, switch, return) |
| `codegen_decl.c` | Declaration code generation (functions, global variables) |
| `codegen_abi.c` | Caller and callee transport of aggregate values (ANVIL's ABI value plans, `byval` and `sret`) |
| `codegen_init.c` | Object initialization from sema's flattened initializer leaves (automatic and static storage) |
| `codegen_vla.c` | Variable-length arrays: runtime dimensions, their evaluation and subscript scaling |
| `codegen_debug.c` | Debug information (`-g`): the module's language and files, the C types, functions and variables |

### Module Responsibilities

**codegen.c** (Main Module)
- Public API: `mcc_codegen_create()`, `mcc_codegen_destroy()`, `mcc_codegen_generate()`
- Local variable management: `codegen_find_local_object()` (none for a function, an enumeration constant or a block-scope
  `extern`), `codegen_add_local()`
- String literal pool: `codegen_get_string_literal()`, each literal a pointer to bytes of the target's plain `char` (`anvil_const_string_of`: `u8` where it is unsigned)
- `va_list` builtins (`__anvil_va_start`, `__anvil_va_copy`, `__anvil_va_arg`): the C `char *` cursor is cast to the `i8 *` cursor ANVIL's contract names
- Label management: `codegen_get_label_block()`
- Function table: `codegen_get_or_declare_func()` (over the static `codegen_find_func()` and `codegen_add_func()`)
- Block management: `codegen_set_current_block()`, `codegen_block_has_terminator()`

**codegen_type.c** (Type Conversion)
- `codegen_type()`: Convert MCC type to ANVIL type
- validates that every lowered object preserves the frontend's ANVIL-derived
  size and ABI alignment
- Handles all type kinds: void, char, short, int, long, float, double, pointer, array, struct, union, function

**codegen_expr.c** (Expression Generation)
- `codegen_expr()`: Generate code for any expression, returns `anvil_value_t*`
- `codegen_lvalue()`: the address an lvalue or a function designator stands for (a
  function's is the function itself, so `&f` and `k = &f` take it, hidden or not by a
  block-scope declaration; a generic selection is its selected association's). A form
  left without an address is an error, never a NULL its caller skips: an assignment whose
  target or value is missing reports one too, so a store is never dropped silently
- `codegen_to_bool()`: Convert value to boolean, avoiding redundant comparisons
- Handles: literals, identifiers, binary/unary operators, ternary, calls, subscript, member access, casts, sizeof, comma

**codegen_stmt.c** (Statement Generation)
- `codegen_stmt()`: Generate code for any statement
- `codegen_compound_stmt()`: Compound statement `{ ... }`
- `codegen_if_stmt()`, `codegen_while_stmt()`, `codegen_do_stmt()`, `codegen_for_stmt()`
- `codegen_switch_stmt()`, `codegen_return_stmt()`
- Handles: break, continue, goto, labels, local variable declarations

**codegen_decl.c** (Declaration Generation)
- `codegen_decl()`: Generate code for any declaration
- `codegen_func()`: Generate code for function definition
- `codegen_global_var()`: Generate code for global variable

## ANVIL Integration

MCC uses the ANVIL library for:
1. **IR construction**: Building typed source IR from C AST nodes
2. **Type representation**: Mapping C types to ANVIL types
3. **Verification**: Rejecting invalid IR before optimization/backend lowering
4. **Optimization**: Running ANVIL's target-independent pass manager
5. **Code generation**: Dispatching to the selected backend. The x86, x86-64, and ARM64 backends run ANVIL's MachineIR/regalloc pipeline; the choice of backend is transparent to MCC, which always emits the same target-independent IR

### Supported Targets

Targets are selected with the `-arch=<name>` (or `--target=<name>`) command-line
flag. MCC parses the name (see `parse_arch()` in `src/main.c`), stores it as an
`mcc_arch_t`, and maps it to an `ANVIL_ARCH_*` value via `mcc_arch_to_anvil()` in
`src/context.c`. A name of architecture, system and linkage (`s370-mvs`,
`s370xa-mvs`, `s390-mvs`, `zarch-zos`: `ANVIL_ABI_MVS_OS`; `s370-arena`,
`s370xa-arena`, `s390-arena`, `zarch-arena`: `ANVIL_ABI_MVS`; `s390x-linux`)
also stores the linkage in `options.abi`, which `mcc_target_abi()` gives in
place of the target model's ABI.
`mcc_codegen_set_target()` then calls `anvil_ctx_set_target()` (and, for the
macOS variant, `anvil_ctx_set_abi(ANVIL_ABI_DARWIN)`). The default when no
`-arch` is given is `x86_64`.

| `-arch=` value(s) | `mcc_arch_t` | ANVIL target | Output Format | Description |
|-------------------|--------------|--------------|---------------|-------------|
| `x86` | `MCC_ARCH_X86` | `ANVIL_ARCH_X86` | AT&T | x86 32-bit |
| `x86_64`, `x64` | `MCC_ARCH_X86_64` | `ANVIL_ARCH_X86_64` | AT&T | x86-64 |
| `s370` | `MCC_ARCH_S370` | `ANVIL_ARCH_S370` | HLASM | IBM S/370 |
| `s370_xa`, `s370xa` | `MCC_ARCH_S370_XA` | `ANVIL_ARCH_S370_XA` | HLASM | IBM S/370-XA |
| `s390` | `MCC_ARCH_S390` | `ANVIL_ARCH_S390` | HLASM | IBM S/390 |
| `zarch`, `z` | `MCC_ARCH_ZARCH` | `ANVIL_ARCH_ZARCH` | HLASM | z/Architecture |
| `ppc32`, `ppc` | `MCC_ARCH_PPC32` | `ANVIL_ARCH_PPC32` | GAS | PowerPC 32-bit |
| `ppc64` | `MCC_ARCH_PPC64` | `ANVIL_ARCH_PPC64` | GAS | PowerPC 64-bit |
| `ppc64le` | `MCC_ARCH_PPC64LE` | `ANVIL_ARCH_PPC64LE` | GAS | PowerPC 64-bit little-endian |
| `arm64`, `aarch64` | `MCC_ARCH_ARM64` | `ANVIL_ARCH_ARM64` | GAS | ARM64 (Linux/AAPCS64) |
| `arm64_macos`, `macos` | `MCC_ARCH_ARM64_MACOS` | `ANVIL_ARCH_ARM64` + Darwin ABI | GAS | ARM64 (Apple Silicon/macOS) |
| `m68k` | `MCC_ARCH_M68K` | `ANVIL_ARCH_M68K` | GAS (Motorola) | Motorola 68000 family and ColdFire (Linux) |

#### Backend maturity and the MachineIR pipeline

The ANVIL x86 (32-bit), x86-64, and ARM64 backends that MCC targets are all
built on ANVIL's MachineIR pipeline (MachineIR lowering, register allocation,
spill/reload, then assembly emission). Because MCC only emits target-independent
ANVIL IR, picking up these backends is purely a matter of selecting the target.

These backends are multi-ABI inside ANVIL:

- **x86-64**: System V (Linux), Darwin (macOS), and Win64.
- **x86 (32-bit)**: cdecl, stdcall, and fastcall.
- **ARM64**: AAPCS64 (Linux) and Darwin (selected by `arm64_macos`).

Validation status for the targets MCC drives directly:

- **x86-64**: validated by execution. `make test-exec` runs the 58 programs in
  `tests/exec/` through MCC and compares their runtime output against the same
  programs built with the native compiler (gcc/clang); all 58 pass on a 64-bit
  host.
- **x86 (32-bit)**: validated by building MCC output with `gcc -m32` and running
  it, with the exception noted below.
- **arm64 / ppc / mainframe (s370/s390/zarch)**: selectable and emit assembly
  for their respective ABIs.

For backend internals (MachineIR, register allocation, per-ABI calling
conventions, instruction selection) see ANVIL's `doc/BACKENDS.md`; CODEGEN.md
covers only the MCC-side IR construction.

#### Known limitation: 64-bit integer arithmetic on 32-bit x86

On the 32-bit `x86` target, ANVIL's backend legalizes 64-bit integers
(`long long`, `i64`/`u64`) into lo/hi register pairs, but only a subset of
operations is implemented for those pairs: loads, stores, comparisons,
bitwise `AND`/`OR`/`XOR`, and integer constants. Runtime 64-bit *arithmetic*
(`add`, `sub`, `mul`, and the shifts `shl`/`shr`/`sar`, as well as
divide/modulo) is **not** supported for the i64 register pairs and causes
lowering to fail. As a result, programs that perform runtime 64-bit math do not
build on `-arch=x86`; this is why the `longlong_arith` execution test (which
multiplies two `long long` values) is excluded on 32-bit. The same code works
on `-arch=x86_64` and the other 64-bit targets.

## Code Generator API

### Data Structures

```c
typedef struct mcc_codegen {
    mcc_context_t *mcc_ctx;
    mcc_symtab_t *symtab;
    mcc_type_context_t *types;

    /* ANVIL context and module */
    anvil_ctx_t *anvil_ctx;
    anvil_module_t *anvil_mod;
    
    /* Current function context */
    anvil_func_t *current_func;
    anvil_block_t *current_block;
    const char *current_func_name;
    mcc_type_t *current_return_type;

    /* Control flow */
    anvil_block_t *break_target;
    anvil_block_t *continue_target;
    struct {
        anvil_block_t *default_block;
        anvil_block_t *exit_block;
        anvil_value_t *switch_value;
    } switch_info;
    
    /* Local variable mapping (name -> anvil_value_t*) */
    struct {
        const char *name;
        anvil_value_t *value;
    } *locals;
    size_t num_locals;
    size_t cap_locals;

    /* String literal pool and goto labels */
    struct {
        const char *str;
        anvil_value_t *value;
    } *strings;
    size_t num_strings;
    size_t cap_strings;

    struct {
        const char *name;
        anvil_block_t *block;
    } *labels;
    size_t num_labels;
    size_t cap_labels;
    
    /* Function and global caches */
    struct {
        mcc_symbol_t *sym;
        anvil_func_t *func;
    } *funcs;
    size_t num_funcs;
    size_t cap_funcs;

    struct {
        const char *name;
        anvil_value_t *value;
    } *globals;
    size_t num_globals;
    size_t cap_globals;
    
    int label_counter;
    mcc_opt_level_t opt_level;
} mcc_codegen_t;
```

### Functions

```c
/* Create and destroy */
mcc_codegen_t *mcc_codegen_create(mcc_context_t *ctx, 
                                   mcc_symtab_t *symtab,
                                   mcc_type_context_t *types);
void mcc_codegen_destroy(mcc_codegen_t *cg);

/* Configuration */
void mcc_codegen_set_target(mcc_codegen_t *cg, mcc_arch_t arch);
void mcc_codegen_set_opt_level(mcc_codegen_t *cg, mcc_opt_level_t level);

/* Single-file code generation */
bool mcc_codegen_generate(mcc_codegen_t *cg, mcc_ast_node_t *ast);

/* Multi-file code generation: declare every unit's definitions, then add each unit */
bool mcc_codegen_declare_definitions(mcc_codegen_t *cg, mcc_ast_node_t *ast);
bool mcc_codegen_add_ast(mcc_codegen_t *cg, mcc_ast_node_t *ast);
bool mcc_codegen_finalize(mcc_codegen_t *cg);

/* Get output */
char *mcc_codegen_get_output(mcc_codegen_t *cg, size_t *len);
```

## Type Mapping

C types are mapped to ANVIL types:

| C Type | ANVIL Type | Size |
|--------|------------|------|
| `char` | `anvil_type_i8` or `anvil_type_u8` | 1 byte |
| `short` | `anvil_type_i16` or `anvil_type_u16` | 2 bytes |
| `int`, `enum` | `anvil_type_i32` or `anvil_type_u32` | 4 bytes |
| `long` | `anvil_type_i32/u32` or `i64/u64` | 4/8 bytes, target data-model dependent |
| `long long` | `anvil_type_i64` or `anvil_type_u64` | 8 bytes |
| `_Bool` | `anvil_type_i1` | 1-byte storage, first-class boolean value |
| `float` | `anvil_type_f32` | 4 bytes |
| `double` | `anvil_type_f64` | target DataLayout |
| `long double` | unsupported | rejected explicitly |
| `void` | `anvil_type_void` | 0 bytes |
| `T*` | `anvil_type_ptr` | 4/8 bytes |
| `T[N]` | `anvil_type_array` | `sizeof(T) * N` |
| local VLA | `anvil_build_alloca_dyn_aligned` of element type, with the declaration's `_Alignas` | runtime count (see below) |
| `struct S` | identified Anvil struct of its members and byte arrays (bit-fields, padding) | the C layout (`types.c`) |
| `union U` | identified Anvil union layout | the C layout |
| function type | `anvil_type_func` and callable `ptr<func>` values | target pointer size |
| `typedef` | unwrapped to its underlying type (`mcc_type_through_typedefs`) | per underlying type |

A variable-length dimension is evaluated once, where it is declared
(`codegen_vla_bind`, through every pointer, array and function return type
derivation, `mcc_type_derived_from`: `int (*)[n]`, `int (*a[2])[n]`,
`int (*(*f)(void))[n]`; `mcc_type_is_variably_modified` tells which
declarations hold one), and its length recorded for the function by its bound
expression: objects of a block-scope VLA typedef, a qualified copy of the type
(`const T`, which copies the array type node) and `typeof` of an object reuse
the length the declaration computed. A typedef evaluates its bounds at the
typedef itself, so changing a variable named in the bound afterwards does not
change the size. A jump past a variably modified typedef or VLA into its scope
is diagnosed when sequential code never reaches the declaration.

A VLA's storage lives until its block ends: each declaration saves the stack's
extent first (`codegen_vla_enter`, `anvil_build_stack_save`) and pushes it on
`vla_saves`, and every way out of the block restores the extent saved before
its first VLA (`anvil_build_stack_restore`): the end of the block
(`codegen_vla_leave`), `break` and `continue` (to the depth the loop or
`switch` started at, `break_vla_depth`, `continue_vla_depth`), and `goto`.
A label records the VLAs in scope where it stands; a backward `goto` restores
the saves its label does not share (`codegen_vla_goto`), and a forward one
branches to a block of its own that `codegen_vla_label` fills when the label
is reached (`vla_jumps`), so the restore releases exactly what the label's
scope does not hold. `return` needs none: the epilogue releases the frame. A
loop that declares `char buf[n]` thus reuses the same storage each iteration.
A jump into the scope of an array is an error (C11 6.8.6.1, 6.8.4.2): a
`goto` whose label has arrays in scope the jump does not
(`codegen_vla_jump_error`, checked when both ends are known), and a `case` or
`default` label after an array the `switch` did not have in scope
(`switch_info.vla_depth`). MCC has no computed `goto *p` (the parser
refuses it), so every jump's target is known.

```c
/* In src/codegen/codegen_type.c */
anvil_type_t *codegen_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);   /* resolve typedefs */
    if (!type) return anvil_type_i32(cg->anvil_ctx);
    
    switch (type->kind) {
        case TYPE_VOID:   return anvil_type_void(cg->anvil_ctx);
        case TYPE_CHAR:   return type->is_unsigned ? anvil_type_u8(cg->anvil_ctx)
                                                    : anvil_type_i8(cg->anvil_ctx);
        case TYPE_SHORT:  return type->is_unsigned ? anvil_type_u16(cg->anvil_ctx)
                                                    : anvil_type_i16(cg->anvil_ctx);
        case TYPE_INT:
        case TYPE_ENUM:   return type->is_unsigned ? anvil_type_u32(cg->anvil_ctx)
                                                    : anvil_type_i32(cg->anvil_ctx);
        case TYPE_LONG: {
            const anvil_arch_info_t *ai = anvil_ctx_get_arch_info(cg->anvil_ctx);
            bool lp64 = ai && ai->ptr_size == 8;
            if (lp64) {
                return type->is_unsigned ? anvil_type_u64(cg->anvil_ctx)
                                         : anvil_type_i64(cg->anvil_ctx);
            }
            return type->is_unsigned ? anvil_type_u32(cg->anvil_ctx)
                                     : anvil_type_i32(cg->anvil_ctx);
        }
        case TYPE_LONG_LONG:
            return type->is_unsigned ? anvil_type_u64(cg->anvil_ctx)
                                     : anvil_type_i64(cg->anvil_ctx);
        case TYPE_BOOL:   return anvil_type_u8(cg->anvil_ctx);
        case TYPE_FLOAT:  return anvil_type_f32(cg->anvil_ctx);
        case TYPE_DOUBLE: return anvil_type_f64(cg->anvil_ctx);
        case TYPE_POINTER:
            return anvil_type_ptr(cg->anvil_ctx, 
                                  codegen_type(cg, type->data.pointer.pointee));
        case TYPE_STRUCT:
        case TYPE_UNION: {
            /* Build struct type from fields */
            int num_fields = type->data.record.num_fields;
            anvil_type_t **field_types = mcc_alloc(cg->mcc_ctx,
                num_fields * sizeof(anvil_type_t*));
            int i = 0;
            for (mcc_struct_field_t *f = type->data.record.fields; f; f = f->next, i++) {
                field_types[i] = codegen_type(cg, f->type);
            }
            return anvil_type_struct(cg->anvil_ctx, NULL, field_types, num_fields);
        }
        case TYPE_FUNCTION: {
            anvil_type_t *ret_type = codegen_type(cg, type->data.function.return_type);
            /* ... build param types ... */
            return anvil_type_func(cg->anvil_ctx, ret_type, param_types, num_params,
                                   type->data.function.is_variadic);
        }
        default:
            return anvil_type_i32(cg->anvil_ctx);
    }
}
```

## Expression Code Generation

Expressions are generated recursively:

```c
/* In src/codegen/codegen_expr.c */
anvil_value_t *codegen_expr(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    switch (expr->kind) {
        case AST_INT_LIT:
            return anvil_const_i32(cg->anvil_ctx, expr->data.int_lit.value);
            
        case AST_IDENT_EXPR: {
            anvil_value_t *ptr = codegen_find_local_object(cg, expr->data.ident_expr.symbol, expr->data.ident_expr.name);
            anvil_type_t *type = codegen_type(cg, expr->type);
            return anvil_build_load(cg->anvil_ctx, type, ptr, "load");
        }
        
        case AST_BINARY_EXPR: {
            anvil_value_t *lhs = codegen_expr(cg, expr->data.binary_expr.lhs);
            anvil_value_t *rhs = codegen_expr(cg, expr->data.binary_expr.rhs);
            
            switch (expr->data.binary_expr.op) {
                case BINOP_ADD:
                    return anvil_build_add(cg->anvil_ctx, lhs, rhs, "add");
                case BINOP_SUB:
                    return anvil_build_sub(cg->anvil_ctx, lhs, rhs, "sub");
                case BINOP_MUL:
                    return anvil_build_mul(cg->anvil_ctx, lhs, rhs, "mul");
                /* ... */
            }
        }
        
        case AST_CALL_EXPR: {
            /* Generate the callee value. This may be a direct function value
             * or a function pointer loaded from memory. */
            anvil_value_t *callee = codegen_expr(cg, expr->data.call_expr.func);
            mcc_type_t *callee_type = codegen_callee_function_type(expr->data.call_expr.func);
            /* Generate arguments and convert them to the fixed parameter type
             * or to the default variadic argument type.  An unprototyped
             * callee is called through the call's own type (see below). */
            anvil_value_t **args = /* ... */;
            anvil_value_t *result = NULL;
            if (!anvil_build_call_checked(cg->anvil_ctx, callee, args,
                                          num_args, "call", &result))
                return NULL;
            return result;
        }
        
        case AST_MEMBER_EXPR: {
            /* Struct field access */
            anvil_value_t *obj = codegen_expr(cg, expr->data.member_expr.object);
            if (expr->data.member_expr.is_arrow) {
                /* obj is already a pointer */
            } else {
                /* Need address of obj */
            }
            int field_idx = find_field_index(/* ... */);
            return anvil_build_struct_gep(cg->anvil_ctx, struct_type, obj, 
                                          field_idx, "field");
        }
        
        /* ... */
    }
}
```

## Statement Code Generation

### Variable Declaration

```c
/* In src/codegen/codegen_stmt.c */
case AST_VAR_DECL: {
    anvil_type_t *type = codegen_type(cg, stmt->data.var_decl.var_type);
    anvil_value_t *alloca = anvil_build_alloca(cg->anvil_ctx, type, 
                                                stmt->data.var_decl.name);
    codegen_add_local(cg, stmt->data.var_decl.name, alloca);
    
    if (stmt->data.var_decl.init) {
        anvil_value_t *init = codegen_expr(cg, stmt->data.var_decl.init);
        anvil_build_store(cg->anvil_ctx, init, alloca);
    }
    break;
}
```

### If Statement

```c
/* In src/codegen/codegen_stmt.c */
case AST_IF_STMT: {
    anvil_value_t *cond = codegen_expr(cg, stmt->data.if_stmt.cond);
    
    anvil_block_t *then_bb = anvil_block_create(cg->anvil_ctx, "if.then");
    anvil_block_t *else_bb = stmt->data.if_stmt.else_stmt 
                            ? anvil_block_create(cg->anvil_ctx, "if.else")
                            : NULL;
    anvil_block_t *end_bb = anvil_block_create(cg->anvil_ctx, "if.end");
    
    anvil_build_br_cond(cg->anvil_ctx, cond, then_bb,
                        else_bb ? else_bb : end_bb);
    
    /* Generate then block */
    codegen_set_current_block(cg, then_bb);
    codegen_stmt(cg, stmt->data.if_stmt.then_stmt);
    anvil_build_br(cg->anvil_ctx, end_bb);
    
    /* Generate else block */
    if (else_bb) {
        codegen_set_current_block(cg, else_bb);
        codegen_stmt(cg, stmt->data.if_stmt.else_stmt);
        anvil_build_br(cg->anvil_ctx, end_bb);
    }
    
    codegen_set_current_block(cg, end_bb);
    break;
}
```

### While Statement

```c
/* In src/codegen/codegen_stmt.c */
case AST_WHILE_STMT: {
    anvil_block_t *cond_bb = anvil_block_create(cg->anvil_ctx, "while.cond");
    anvil_block_t *body_bb = anvil_block_create(cg->anvil_ctx, "while.body");
    anvil_block_t *end_bb = anvil_block_create(cg->anvil_ctx, "while.end");
    
    /* Save break/continue targets */
    anvil_block_t *old_break = cg->break_target;
    anvil_block_t *old_continue = cg->continue_target;
    cg->break_target = end_bb;
    cg->continue_target = cond_bb;
    
    anvil_build_br(cg->anvil_ctx, cond_bb);
    
    /* Condition */
    codegen_set_current_block(cg, cond_bb);
    anvil_value_t *cond = codegen_expr(cg, stmt->data.while_stmt.cond);
    anvil_build_br_cond(cg->anvil_ctx, cond, body_bb, end_bb);
    
    /* Body */
    codegen_set_current_block(cg, body_bb);
    codegen_stmt(cg, stmt->data.while_stmt.body);
    anvil_build_br(cg->anvil_ctx, cond_bb);
    
    /* End */
    codegen_set_current_block(cg, end_bb);
    
    /* Restore break/continue targets */
    cg->break_target = old_break;
    cg->continue_target = old_continue;
    break;
}
```

### Function Generation

```c
/* In src/codegen/codegen_decl.c */
void codegen_func(mcc_codegen_t *cg, mcc_ast_node_t *func)
{
    if (!func->data.func_decl.is_definition) return;  /* prototype only */

    /* Build the function type (params, including struct/union by reference) */
    anvil_type_t *ret_type = codegen_type(cg, func->data.func_decl.func_type);
    anvil_type_t **param_types = /* codegen_param_type() per param ... */;
    anvil_type_t *func_type = anvil_type_func(cg->anvil_ctx, ret_type,
                                               param_types, num_params, false);

    /* Create function; linkage follows the C `static` keyword */
    anvil_linkage_t linkage = func->data.func_decl.is_static ?
        ANVIL_LINK_INTERNAL : ANVIL_LINK_EXTERNAL;
    cg->current_func = anvil_func_create(cg->anvil_mod, func->data.func_decl.name,
                                          func_type, linkage);
    cg->current_func_name = func->data.func_decl.name;  /* for __func__ */
    cg->current_return_type = func->data.func_decl.func_type;

    /* Make the entry block current */
    anvil_block_t *entry = anvil_func_get_entry(cg->current_func);
    codegen_set_current_block(cg, entry);

    cg->num_locals = 0;
    cg->num_labels = 0;

    /* Materialize parameters as locals */
    for (int i = 0; i < num_params; i++) {
        anvil_value_t *param = anvil_func_get_param(cg->current_func, i);
        if (codegen_type_pass_by_reference(param_mcc_type)) {
            /* struct/union args arrive as a pointer; use it directly */
            codegen_add_local(cg, name, param);
            continue;
        }
        /* Scalars get a stack slot so their address can be taken */
        anvil_value_t *slot = anvil_build_alloca(cg->anvil_ctx, param_types[i], name);
        anvil_build_store(cg->anvil_ctx, param, slot);
        codegen_add_local(cg, name, slot);
    }

    /* Generate function body */
    codegen_stmt(cg, func->data.func_decl.body);

    /* Add implicit return if the last block has no terminator */
    if (!codegen_block_has_terminator(cg)) {
        if (ret_type == anvil_type_void(cg->anvil_ctx)) {
            anvil_build_ret_void(cg->anvil_ctx);
        } else {
            anvil_build_ret(cg->anvil_ctx, anvil_const_i32(cg->anvil_ctx, 0));
        }
    }
}
```

Struct and union parameters are passed by reference: `codegen_param_type()`
wraps them in `anvil_type_ptr`, and the incoming pointer value is registered
directly as the local (no extra `alloca`/`store`).

## Local Variable Management

Local variables are tracked by name:

```c
static anvil_value_t *find_local(mcc_codegen_t *cg, const char *name)
{
    for (size_t i = 0; i < cg->num_locals; i++) {
        if (strcmp(cg->locals[i].name, name) == 0) {
            return cg->locals[i].value;
        }
    }
    return NULL;
}

void codegen_add_local(mcc_codegen_t *cg, const char *name, anvil_value_t *value)
{
    if (cg->num_locals >= cg->cap_locals) {
        /* Grow array */
    }
    cg->locals[cg->num_locals].name = name;
    cg->locals[cg->num_locals].value = value;
    cg->num_locals++;
}
```

## Function Values and External Function Handling

External functions (like `printf`) are declared on first use. ANVIL stores the canonical signature as `ANVIL_TYPE_FUNC`,
while `anvil_func_get_value()` exposes a callable `ptr<func>` value for direct calls and function-pointer expressions.
The cache lives in `cg->funcs` (keyed by `mcc_symbol_t*`), and declarations are created with
`anvil_func_declare_linkage()`:

```c
/* In src/codegen/codegen.c, simplified */
anvil_func_t *codegen_get_or_declare_func(mcc_codegen_t *cg, mcc_symbol_t *sym, anvil_type_t *call, anvil_type_t **declared)
{
    if (sym->entity)
        sym = sym->entity;                      /* a block-scope declaration's function */
    size_t index;
    if (codegen_find_func(cg, sym, &index))     /* by symbol, else by link name */
        return cg->funcs[index].func;           /* *declared = cg->funcs[index].type */

    anvil_type_t *func_type = codegen_declaration_type(cg, sym, call);
    anvil_func_t *func = anvil_func_declare_linkage(cg->anvil_mod, codegen_link_name(sym, sym->name), func_type,
                                                    codegen_symbol_linkage(sym));
    codegen_add_func(cg, sym, func, func_type); /* add to cg->funcs */
    return func;
}
```

The callable value used at a call site or for a function-pointer expression is then obtained with `anvil_func_get_value(func)` (see `codegen_expr.c`).

One external name is one ANVIL function, whatever MCC symbol names it. Sema links a block-scope function declaration
(an implicit C89 one, or `extern`) to the declaration it names (`mcc_symbol_t.entity`, C11 6.2.2p4; it also takes that
declaration's prototype when it has none, the composite type of 6.2.7p4), and a symbol whose link name another symbol
has already declared takes that function. `mcc_codegen_declare_definitions` declares the functions each unit defines, with
their definitions' types, before any body is lowered (for several input files, every unit's before the first body), so a
definition always finds its declaration with its own type. The first declaration of another function takes the symbol's
type, or for a function without a prototype the type of the call that declares it (`codegen_declaration_type`), so its
calls that agree with the first are direct. Each entry of `cg->funcs` keeps the ANVIL type the function was declared
with.

Every call lowers the callee's C function type (lowered function types are cached on the `mcc_type_t`). A call of a
function without a prototype passes each argument after the default argument promotions (a `float` as a `double`, a
`char` or a `short` as an `int`), as a named parameter of the promoted type: `codegen_unprototyped_call_type` builds that
function type for the call. `codegen_callee` gives the callee: a function symbol's function, a direct call when it was
declared with the call's type (`anvil_types_equal`), else a `bitcast` of it to a pointer to the call's type, an indirect
call. A function pointer is cast the same way for a call without a prototype. A function designator that is not called
(`handler == f`, `p = f`) goes through `codegen_callee` with its own type, so it has its C type whatever type the
function was declared with. A file-scope pointer initialized with a function of another type takes its address through
`anvil_const_ptr_cast`.

## Generated Assembly Example

For this C code:

```c
int add(int a, int b) {
    return a + b;
}
```

MCC generates (for S/370):

```asm
ADD      DS    0H
         STM   R14,R12,12(R13)    Save caller's registers
         LR    R12,R15            Copy entry point to base reg
         USING ADD,R12            Establish addressability
         LR    R11,R1             Save parameter list pointer
*        Set up save area chain
         LA    R2,72(,R13)
         ST    R13,4(,R2)
         ST    R2,8(,R13)
         LR    R13,R2
*
ADD$ENTRY DS    0H
         L     R2,0(,R11)         Load addr of param 0
         L     R2,0(,R2)          Load param value
         ST    R2,88(,R13)        Store to stack slot
         L     R2,4(,R11)         Load addr of param 1
         L     R2,0(,R2)          Load param value
         ST    R2,92(,R13)        Store to stack slot
         L     R2,88(,R13)        Load a
         L     R3,92(,R13)        Load b
         AR    R2,R3              Add registers
         LR    R15,R2             Result in R15
*        Function epilogue
         L     R13,4(,R13)
         L     R14,12(,R13)
         LM    R0,R12,20(,R13)
         BR    R14
         DROP  R12
```

## Multi-File Compilation

MCC supports compiling multiple source files into a single output. This is useful for projects with separate compilation units.

### Usage

```bash
# Compile multiple files into one output
./mcc -o output.s file1.c file2.c file3.c

# With verbose output
./mcc -v -arch=x86_64 -o output.s main.c utils.c math.c
```

### How It Works

1. **Parsing Phase**: Each file is preprocessed and parsed independently, producing separate ASTs
2. **Semantic Analysis**: All ASTs are analyzed with a shared symbol table, allowing cross-file references
3. **Code Generation**: `mcc_codegen_declare_definitions()` declares the functions every AST defines and the objects it
   defines with an initializer, with their definitions' types, then all ASTs are added to a single ANVIL module using
   `mcc_codegen_add_ast()`
4. **Finalization**: `mcc_codegen_finalize()` is called to complete code generation
5. **Output**: A single assembly file containing all functions and globals

### API for Multi-File

```c
/* Create codegen with shared symbol table */
mcc_codegen_t *cg = mcc_codegen_create(ctx, shared_symtab, shared_types);
mcc_codegen_set_target(cg, arch);

/* Declare every file's definitions first: a call in one file takes the
 * definition's type of a function another file defines, and an object
 * another file initializes keeps its initializer's type */
bool declared = true;
for (int i = 0; i < num_files; i++)
    declared = mcc_codegen_declare_definitions(cg, asts[i]) && declared;

/* Add each file's AST */
for (int i = 0; declared && i < num_files; i++) {
    mcc_codegen_add_ast(cg, asts[i]);
}

/* Finalize and get output */
mcc_codegen_finalize(cg);
char *output = mcc_codegen_get_output(cg, &len);
```

### Cross-File References

Functions declared in one file can be called from another:

**math.c:**
```c
int add(int a, int b) {
    return a + b;
}
```

**main.c:**
```c
int add(int a, int b);  /* Declaration */

int main(void) {
    return add(1, 2);   /* Call function from math.c */
}
```

## Optimization

MCC supports optimization levels:

| Flag | Level | Description |
|------|-------|-------------|
| `-O0` | None | No optimization (default) |
| `-Og` | Debug | Debug-friendly: copy propagation, store-load propagation |
| `-O1` | Basic | Og + constant folding, dead code elimination |
| `-O2` | Standard | O1 + CFG simplification, strength reduction, memory opts (load elimination replaces store-load propagation), CSE |
| `-O3` | Aggressive | O2 today; loop-unroll is reserved in ANVIL but disabled in the built-in pass table |

Optimizations are performed by ANVIL on the IR before code generation.

### Facts MCC gives ANVIL

ANVIL can only use what the IR states. MCC passes the C facts it knows:

- **No-wrap arithmetic.** A signed `+`, `-` or `*` of `int` rank or wider
  (compound assignments and increments included) is marked no-wrap
  (`anvil_set_no_wrap`) unless `-fwrapv`; a pointer difference divides
  exactly by the element size (`codegen_signed_arith`, `codegen_pointer_diff`).
- **Effective types.** A scalar load or store through an lvalue takes the
  ANVIL alias class of its type (`codegen_alias_class`): one root, `c.object`,
  with a child per class: integers by size (a signed type and its unsigned
  one, an enumeration and its integer type, share one), `_Bool`, floating
  types by size, pointers. Character types, aggregates, complex types and any
  lvalue that selects a union member (through members and array elements, an
  anonymous union included) take none, so they may touch any object, as C
  allows. A read of one class never sees a store of another (C11 6.5p6
  and p7: such a read is undefined, the store having set the effective type
  of allocated memory), which is the promise ANVIL takes from the classes;
  two stores, or a read and a later store, keep their order. Creating a
  class that fails is a compile error. `-fno-strict-aliasing` tags nothing.
- **Read-only objects.** A `const`, non-volatile object with static storage,
  at file scope or a block-scope `static`, and the string literal behind a
  pointer in a static initializer are constant globals
  (`anvil_global_set_constant`, `codegen_object_is_readonly`): targets place
  them in read-only storage and the optimizer folds loads at constant offsets
  from their initializers, `const` struct and union objects included (their
  qualifiers live on a variant of the type, docs/TYPES.md). A struct or union
  is copied from and to its address as an ANVIL block copy
  (`codegen_copy_object`, `anvil_build_mem_copy`) and zeroed as a block fill
  (`codegen_zero_object`, `anvil_build_mem_fill`), whatever its size: ANVIL's
  SROA splits those of a small local object into its fields, and the lowering
  expands the others or sends them to `memcpy` and `memset`. A copy of a
  volatile object accesses it in its widest aligned units (unrolled up to 64,
  a loop above). A struct assigned to itself is a copy
  onto itself, which ANVIL's copy allows. A global's address is a zero GEP of
  it (`codegen_object_address`), as for `&global`.
- **Block memory routines.** The module registers `memcpy`, `memmove`,
  `memset` and `memcmp` as ANVIL's routines for the block operations it does
  not expand (`anvil_module_set_mem_routine`, `codegen_create_module` in
  `codegen.c`), with or without `-fno-builtin` (GCC and clang call them
  for large copies even freestanding). The i386 target leaves `memmove`
  out (`slow_library_move` in its target model, `target.c`): the i386
  glibc measured (2.44, i686, whose routines have no SSE variants chosen at
  run time) moves with `rep movsl` in both directions (backward after
  `std`), and ANVIL's expansion beats it. Measured in user cycles, three
  runs on a loaded machine (provisional until a run on an idle one; the
  runs of one case differ by up to 20 percent), clang calling `memmove` /
  MCC calling it / MCC
  inline, on the default Pentium 4 (16-byte SSE2 loops): a 1 MiB move up by
  4 bytes, 400 times, 190M / 184M / 64M; the same down, 171M / 174M / 65M;
  moves of 1 to 300 bytes, 4 million times, 1268M / 1295M / 149M; moves of
  4 to 36 KiB, 40000 times, 341M / 345M / 78M; the bench kernel `idioms`
  (sorted insertions shift by one), clang 15.5M, MCC calling 31.3M, MCC
  inline 14.3M. On the i486 (4-byte loops) the expansion is as fast for 1
  MiB (173M to 218M against 187M to 218M) and faster below (369M against
  1283M for 1 to 300 bytes, 299M to 318M against 340M to 364M for 4 to 36
  KiB). The other routines stay registered: `memset` and `memcmp` of the
  same library win at some sizes (a 1 MiB `memset` 51M called against 58M
  inline; `memcmp` 200M against 328M for 1 MiB, 350M against 540M for 1
  to 300 bytes); `memcpy` loses to the expansion (182M called against 98M
  inline for 1 MiB, 376M against 141M for 1 to 300 bytes) and stays
  registered until the i386 copy forms are settled (doc/REVIEW.md, R213
  and R219). Leaving `memmove` out changes the i386 code of one bench
  kernel (`tests/bench`), `idioms`. `builtins/memory_moves.c` in
  `tests/run_builtin_tests.sh` checks which targets call it. Unless
  `-fno-builtin`/`-ffreestanding`, a direct call of one of them with its standard shape is
  the matching block operation (`codegen_memory_routine`): small and
  constant sizes become inline loads and stores, the others call the routine
  where one is registered;
  `memset` stores its value converted to `unsigned char`, `memcpy`,
  `memmove` and `memset` return their first argument. `__builtin_memcpy`,
  `__builtin_memmove`, `__builtin_memset` and `__builtin_memcmp` (declared
  on their first use with the routines' prototypes, `builtins.c`) are the
  same operations whatever `-fno-builtin` says
  (`tests/run_builtin_tests.sh`, in `make test-all`, checks both on every
  target, and that a builtin declared with another prototype is an error).
  A call through a pointer stays a call.
- **Branch hints.** `__builtin_expect(value, expected)` is `value`; when a
  branch's condition is such a call with a constant expected value, its
  negation, the call compared for equality with a constant, or `&&`/`||` of
  such conditions (true when both are or either is, false the other way)
  (`codegen_branch_hint`, after the `br_cond` of `if`, `while`, `do`, `for`,
  `?:` and each `&&`/`||` operand), the branch gets
  `anvil_block_set_branch_hint` on its likely side. `switch
  (__builtin_expect(x, k))` makes the case labelled k (in the promoted
  controlling type, `mcc_type_wrap_value`), else the default, likely: on
  the IR switch, and on each compare of the chain (a range's two compares
  by where k lies). `make test-branch-hints` reads the weights in the IR
  dump. A function declared `_Noreturn`, `[[noreturn]]` or
  `__attribute__((noreturn))`, or a C library routine that never returns
  (`exit`, `abort`, ...; `library_routines`), is an ANVIL noreturn
  function, one declared `__attribute__((cold))` a cold one
  (`codegen_mark_function`): ANVIL makes the paths calling them unlikely and
  places them out of the way. `__attribute__((const))` gives the function
  the effects of a call that touches no memory, `pure` one that only reads
  it (each still captures pointers and may trap, so a guarded call is not
  run ahead of its guard); a library routine's own effects, set after, take
  their place. The hint reads through casts that keep the
  value (to an integer type no narrower).
- **Loop idioms.** Each function permits ANVIL's loop idiom recognition
  (`anvil_func_set_loop_idioms`, `codegen_decl.c`) unless `-fno-builtin`/
  `-ffreestanding`: a loop that only fills or copies memory one element per
  pass becomes a block operation, which a run-time size sends to `memset`,
  `memcpy` or `memmove` where registered (above) as clang's loop idiom
  recognition does; under those flags such loops stay loops
  (`builtins/memory_loops.c` in
  `tests/run_builtin_tests.sh`).
- **Library routine effects.** Unless `-fno-builtin`/`-ffreestanding`, an
  external declaration of a standard routine with its standard shape (the
  name is reserved, C11 7.1.3) gets the effects C fixes for it
  (`library_routines` in `codegen.c`, `anvil_func_set_effects`): `abs`,
  `fabs`, `floor`, `ceil`, `trunc`, `round`, `copysign`, `fmin`, `fmax` have
  none; the other math routines (`sqrt`, `sin`, `exp`, `pow`, ...) only write
  `errno`, which `-fno-math-errno` drops; the `<ctype.h>` classes read the
  locale's tables (and may fault on an argument out of their range);
  `strlen`, `strcmp`, `memcmp`, `strchr`, `strstr` and the other reading
  `<string.h>` routines read memory through their arguments only, and
  `memcpy`, `memmove` and `memset` write through them
  (`arguments_only`, `anvil_func_set_argument_memory_only`) and may fault on
  a bad pointer, and those returning a pointer into their argument keep it
  captured. Load elimination keeps values across such calls, CSE
  reuses the result of an equal earlier call, and DCE drops an unused call
  that writes nothing and cannot trap. Functions the program defines need no
  table: ANVIL infers their effects. The `sqrt`/`sqrtf` instruction lowering
  (`codegen_math_routine`) recognizes the routine through the same table;
  it calls the library only for an argument below zero, the one domain
  error C defines for `sqrt` (C11 7.12.7.5; a NaN or -0.0 is none), a test
  the optimizer drops when the argument is never below zero (a sum of
  squares).
- **Paths that end the program.** A function that never returns (declared
  `_Noreturn` in C11, or `exit`, `_Exit`, `quick_exit`, `abort`,
  `longjmp`) is an ANVIL noreturn function (`anvil_func_set_noreturn`,
  `codegen_mark_function`): ANVIL takes the blocks calling it as rarely run
  and back ends lay them out after the rest of the function. The library
  call of `sqrt` for a domain error is cold (`anvil_block_set_cold`).
- **Routines that return twice.** A function calling `setjmp`, `_setjmp`,
  `__setjmp`, `sigsetjmp`, `__sigsetjmp`, `savectx`, `vfork` or
  `getcontext` (declared, not defined by the program:
  `codegen_call_returns_twice`) keeps its frame and its calls:
  `anvil_func_set_tail_calls(func, false)`, so none of its calls becomes a
  jump that releases the frame the second return comes back to.

`tests/exec/library_facts_c11.c`, `tests/exec/qualified_views_c23.c`,
`tests/exec/const_records_c11.c` and `tests/exec/block_memory_c99.c` run
these against clang.

### Debug-Friendly Optimization (-Og)

The `-Og` level provides minimal IR cleanup without aggressive transformations:
- **Copy Propagation**: Replaces uses of copied values with originals
- **Store-Load Propagation**: Eliminates redundant loads after stores to same address

This level is ideal for debugging because it:
- Removes obvious redundancies that make assembly hard to read
- Preserves the original program structure
- Does not eliminate "unused" variables (useful for debugging)
- Does not fold constants (expressions remain as written)

### Debug Information (-g)

With `-g` the module's first debug file is the first input, in the working
directory (`options.debug_directory`, which the driver takes from the host
layer's `current_directory`), and every file a location names is added as it
first appears (`anvil_module_add_debug_file`). A function's entry branch
takes the location of the body's first statement, so code the optimizer puts
on that edge (a loop's preheader) is past the prologue.
`codegen_debug_loc` sets the builder's location: each statement (a compound
statement aside) and each expression takes its own while its code is built,
and an expression gives its parent's back when it is done; a function takes
its declaration's (`anvil_func_set_debug_loc`). ANVIL carries the locations
through the optimizer to the line table (doc/BACKENDS.md in the ANVIL tree,
"Debug Information"). Without `-g`, or with `-g0`, no location is set.

`codegen_debug.c` describes the program through ANVIL's debug type API
(doc/API.md in the ANVIL tree, "Debug types and variables"):

- The module names its language from `-std` (C89 for C89, C90 and the
  default, C99 for C99, C11 otherwise) and "MCC" as its producer.
- `codegen_debug_type` gives each C type its debug type once, cached on the
  type: the scalars with their C names and encodings, pointers, arrays,
  structures and unions (a record used before its definition is completed
  at its next use after the definition, or at the end of the translation
  unit), enumerations with their constants, function
  types (prototyped unless declared without a prototype: with `()` before
  C23, or implicitly in C89; under C23's `MCC_FEAT_EMPTY_PARAMS_VOID` a
  `()` declares no parameters, so its calls are checked as `(void)`'s and
  `-g` describes it as prototyped), and const and volatile. Typedef names are not kept: MCC resolves them while parsing
  (doc/REVIEW.md in the ANVIL tree, R145).
- `codegen_debug_function` gives a defined function its type;
  `codegen_debug_variable` declares each parameter (with its position) and
  each local at the ALLOCA holding it, and `codegen_debug_global` each
  global the module defines.

At `-O0` every parameter and local is shown with its value. At `-O1` and
above the globals and the locals that stay in memory (one whose address is
taken, or an aggregate the optimizer does not split) keep their locations;
a local promoted to registers is shown without a value (R143).

`tests/run_debug_info_tests.sh` (part of `make test-all`) checks that `-g`
changes no instruction: the exec tests' text with `-g`, its debug
information removed (`tests/strip_debug.c` in the ANVIL tree), is their text
without it, on targets of both line-table forms, at `-O0` and `-O2`. It then
verifies the debug information of `tests/debug/gdb_program.c` on each target
with `llvm-dwarfdump --verify` (`tests/run_dwarf_verify.sh`), and reads
from `tests/debug/prototypes.c` and `tests/debug/implicit_c89.c` which
functions are described as prototyped. The ANVIL
tree's `make test-gdb` debugs MCC's `-g` programs in gdb at `-O0` and `-O1`.

## IR Dump

MCC can dump the ANVIL IR for debugging purposes using the `-dump-ir` flag:

```bash
# Generate assembly and IR dump
./mcc -arch=arm64_macos -dump-ir -o output.s input.c

# The IR dump is written to output.s.ir
```

### IR Dump Output

The IR dump shows the intermediate representation before code generation:

```
; ANVIL IR Dump

; ModuleID = 'mcc_output'
; Functions: 2, Globals: 0

define external i32 @main() {
; Stack size: 0 bytes, max call args: 2
entry:
    %v1 = call i32 @add, 5, 3
    ret %v1

}

define external i32 @add(i32 %a, i32 %b) {
; Stack size: 0 bytes, max call args: 0
entry:
    %v3 = add i32 %a, %b
    ret %v3

}
```

### IR Dump Features

- **Module information**: Shows module name, function count, and global count
- **Function signatures**: Shows return type, name, and parameters
- **Stack information**: Shows stack size and max call arguments per function
- **Basic blocks**: Shows block names with predecessor information
- **Instructions**: Shows operation, result type, and operands
- **String escaping**: String constants are properly escaped (`\n`, `\t`, `\0`, etc.)

### Using IR Dump for Debugging

The IR dump is useful for:

1. **Verifying code generation**: Check that the AST is correctly translated to IR
2. **Understanding optimization**: Compare IR before and after optimization passes
3. **Debugging backend issues**: Isolate whether a bug is in IR generation or backend
4. **Learning ANVIL IR**: See how C constructs map to IR operations

## Recent Fixes

### Long Long Literals

Integer literals with `LL` or `ULL` suffix now use `anvil_const_i64`:

```c
/* In codegen_expr.c - codegen_expr() */
case AST_INT_LIT: {
    switch (expr->data.int_lit.suffix) {
        case INT_SUFFIX_LL:
        case INT_SUFFIX_ULL:
            return anvil_const_i64(cg->anvil_ctx, (int64_t)expr->data.int_lit.value);
        case INT_SUFFIX_L:
        case INT_SUFFIX_UL:
            return anvil_const_i64(cg->anvil_ctx, (int64_t)expr->data.int_lit.value);
        default:
            return anvil_const_i32(cg->anvil_ctx, (int32_t)expr->data.int_lit.value);
    }
}
```

### C99 For Loop Declarations

For loops with declarations now handle `init_decl`:

```c
/* In codegen_stmt.c - codegen_for_stmt() */
if (stmt->data.for_stmt.init_decl) {
    codegen_stmt(cg, stmt->data.for_stmt.init_decl);
} else if (stmt->data.for_stmt.init) {
    codegen_expr(cg, stmt->data.for_stmt.init);
}
```

### C99 `__func__` Support

The `__func__` predefined identifier generates a string literal with the function name:

```c
/* In codegen_expr.c - codegen_expr() */
if (expr->data.ident_expr.is_func_name) {
    const char *func_name = cg->current_func_name ? cg->current_func_name : "";
    return codegen_get_string_literal(cg, func_name);
}
```

The `current_func_name` is set when generating a function:

```c
/* In codegen_decl.c - codegen_func() */
cg->current_func_name = func->data.func_decl.name;
```

### Target DataLayout and `sizeof`

`mcc_type_context_create()` selects the requested ANVIL target/ABI and copies
its public `anvil_data_layout_t`. Primitive, pointer, array, struct, union and
enum layouts are computed once from that contract during parsing. `sizeof`,
`_Alignof`, constant evaluation, field offsets and code generation all consume
that same stored layout. `codegen_type()` additionally compares each composite
ANVIL type against the frontend size/alignment and rejects any divergence.
There is no host-size fallback or codegen-side `sizeof` heuristic.

### Enum Constants in Expressions

Enum constants are now properly handled in code generation:

```c
/* In codegen_expr.c - codegen_expr() */
case AST_IDENT_EXPR: {
    mcc_symbol_t *sym = expr->data.ident_expr.symbol;
    
    /* Enum constant - return its integer value */
    if (sym && sym->kind == SYM_ENUM_CONST) {
        return anvil_const_i32(cg->anvil_ctx, sym->data.enum_value);
    }
    /* ... other identifier handling ... */
}
```

### Switch Statement with Multiple Statements per Case

The switch statement codegen now correctly handles multiple statements between case labels:

```c
/* In codegen_stmt.c - codegen_switch_stmt() */
/* In C, case labels are just labels - statements continue until break/return */
mcc_ast_node_t *body = stmt->data.switch_stmt.body;
if (body && body->kind == AST_COMPOUND_STMT) {
    anvil_block_t *current_case_block = NULL;
    
    for (size_t i = 0; i < body->data.compound_stmt.num_stmts; i++) {
        mcc_ast_node_t *s = body->data.compound_stmt.stmts[i];
        
        if (s->kind == AST_CASE_STMT) {
            /* Switch to this case's block */
            current_case_block = case_blocks[case_idx++];
            codegen_set_current_block(cg, current_case_block);
            /* Generate the case's direct statement if any */
            if (s->data.case_stmt.stmt) {
                codegen_stmt(cg, s->data.case_stmt.stmt);
            }
        } else if (current_case_block) {
            /* Regular statement - add to current case block */
            codegen_stmt(cg, s);
        }
    }
}
```

### Boolean Conversion Optimization

The `codegen_to_bool()` function avoids generating redundant comparisons when a value is already boolean (result of a comparison instruction):

```c
/* In codegen_expr.c */
anvil_value_t *codegen_to_bool(mcc_codegen_t *cg, anvil_value_t *val)
{
    if (!val) return NULL;
    
    /* Check if value is already boolean (comparison result) */
    if (anvil_value_is_bool(val)) {
        return val;  /* No conversion needed */
    }
    
    /* Not a boolean, need to compare with zero */
    anvil_value_t *zero = anvil_const_i32(cg->anvil_ctx, 0);
    return anvil_build_cmp_ne(cg->anvil_ctx, val, zero, "tobool");
}
```

This optimization is used in control flow statements (`if`, `while`, `do`, `for`) to avoid generating:
```asm
cmp x9, x10       ; Original comparison (i <= n)
cset x0, le       ; Set boolean result
strb w0, [stack]
ldrsb x9, [stack]
cmp x9, #0        ; REDUNDANT - comparing boolean with 0
cset x0, ne       ; REDUNDANT - setting boolean again
cbnz x9, .body
```

With the optimization, we get:
```asm
cmp x9, x10       ; Original comparison (i <= n)
cset x0, le       ; Set boolean result
strb w0, [stack]
ldrsb x9, [stack]
cbnz x9, .body    ; Direct branch on boolean
```

**Savings:** 2 instructions per loop iteration.

### Records, bit-fields and `#pragma pack`

`mcc_type_complete_struct` and `mcc_type_complete_union` (`types.c`) lay a
record out: each member's offset (and a bit-field's first bit,
`bit_offset`), the size and the alignment, under the target's rules
(`mcc_target_model_t`): GCC's, those of the System V psABIs and AAPCS64, where
a bit-field starts where the one before ended unless it would cross a boundary
of its declared type's alignment and a zero-width one moves to that boundary;
Microsoft's C compiler's on x86-64 Windows (`ms_bitfields`), where consecutive
bit-fields share a unit of their declared type's size while that size stays the
same and the unit has room, every bit-field aligns the record, and a zero-width
one after a bit-field moves the next member to a boundary of its type (the
MinGW compilers differ from cl for a zero-width bit-field in a union, where cl
gives it its type's size, and under `#pragma pack`, which cl lets cap its
alignment); AAPCS64's unnamed bit-fields align the record
(`unnamed_bitfields_align`); GCC's m68k ignores a bit-field's declared type
(`bitfield_type_ignored`: no `PCC_BITFIELD_TYPE_MATTERS`), so a bit-field
starts where the member before ended, crossing any boundary (`struct {
char c; unsigned a : 4, b : 30; }` is 6 bytes aligned to 1 there); a
zero-width one moves to `empty_bitfield_align` bytes (GCC's
`EMPTY_FIELD_BOUNDARY`, 16 bits on m68k) whatever its type and aligns the
record, and one as wide as an integer type (8, 16, 32 or 64 bits) at a
multiple of that type's alignment, named or not, aligns the record as that
integer would (`struct { int x : 16; }` is 2 bytes aligned to 2, and so is
`union { char c; int : 16; }`; `struct { char a; int : 16; }`, whose field
starts at byte 1, stays 3 bytes aligned to 1). Exec
`bitfield_layout_c99` prints such records against the reference compiler,
and `tests/bitfield_layout_fuzz.py` compares random records with it under
qemu, through the rows of `tests/run_qemu.py`. The
`#pragma pack` value in effect where the
definition's `{` stands caps every member's alignment (`_Alignas` included)
and lets a bit-field cross its type's boundaries. A big-endian target
allocates bit-fields from the most significant bit.

`codegen_record_type` (`codegen_type.c`) lowers the layout to an identified
ANVIL struct (a union layout for a union): the members, anonymous records
included, and byte arrays for the gaps between them that hold named
bit-fields (`mcc_struct_field.anvil_index`, `storage_offset`, `storage_size`;
a zero-width bit-field ends one, as it ends a memory location) or padding the members' own alignments do not make. A member the record
places below its type's alignment, or a record less aligned than that type,
is wrapped in a one-field packed struct (`anvil_wrapped`,
`codegen_member_wrapper`), so the target ABIs see an unaligned member, as the
C compilers do when they pass the record by value; the first field's
alignment (`anvil_type_struct_set_body_aligned`) gives the record its C
alignment where no member does.

`codegen_bitfield.c` reads and writes a bit-field through loads and stores of
1, 2, 4 or 8 bytes of its byte array, never outside it (other members' bytes
may be written by another thread, C11 3.14): one run of those sizes holding
the field where one fits, else the fewest runs covering exactly its bytes. A
volatile bit-field on AAPCS64 (`volatile_bitfield_containers`, AAPCS64
8.1.8.5) is read and written through the naturally aligned unit of its
declared type holding it where that unit lies in its array, as Clang does.
The field's bit `i` is bit `i + d` of a run of `s` bytes at byte `S`, with
`d = b - 8S` on a little-endian target and `d = 8(S + s) - b - w` on a
big-endian one (`b` the field's first bit, `w` its width). A read shifts the
runs into place, masks, and sign-extends a signed field (an enum one is
signed only with a negative enumerator, as GCC's and Clang's unsigned
underlying type has it, `mcc_type_bitfield_signed`); a write masks the value
into each run, loading and keeping the other bits of a run the field does not
cover. Assignments, compound assignments, increments and initializers write
through a place (`codegen_place`: an object's address, or a bit-field's
record), and an assignment's value is what the bit-field then holds. A
static initializer sets the bit-fields' bits in the bytes of their arrays
(`codegen_bitfield_bytes`).

A bit-field's type carries its width (`mcc_type_bitfield`), which its integer
promotion follows: below int's width to `int`, at it to `int` or `unsigned
int` by its signedness, wider it keeps its type; an assignment, a compound
assignment, a prefix increment and a comma expression keep the width, a
postfix increment and `typeof` of an expression do not (Clang's rules).
