/*
 * MCC - Micro C Compiler
 * Code Generator Internal Header
 * 
 * This file contains internal structures, constants, and function
 * declarations used by the code generator implementation.
 */

#ifndef MCC_CODEGEN_INTERNAL_H
#define MCC_CODEGEN_INTERNAL_H

#include "anvil/anvil.h"
#include "anvil/anvil_opt.h"
#include "mcc.h"
#include "builtins.h"

/* ============================================================
 * Architecture Mapping (codegen.c)
 * ============================================================ */

/* Check if architecture uses Darwin ABI */
bool codegen_arch_is_darwin(mcc_arch_t arch);
/* Whether the target stores the least significant byte first. */
bool codegen_little_endian(mcc_codegen_t *cg);

/* ============================================================
 * Local Variable Management (codegen.c)
 * ============================================================ */

/* The local an identifier resolved to `sym` names, NULL when it names none:
 * a function, an enumeration constant or a block-scope extern denotes the
 * same entity as outside the function even where a local of the same name
 * is hidden by it (C11 6.2.1p4); locals are found by name. */
anvil_value_t *codegen_find_local_object(mcc_codegen_t *cg, const mcc_symbol_t *sym, const char *name);

/* Add local variable */
void codegen_add_local(mcc_codegen_t *cg, const char *name, anvil_value_t *value);

/* Get or create global variable reference */
anvil_value_t *codegen_get_or_add_global(mcc_codegen_t *cg, const char *name, anvil_type_t *type, anvil_linkage_t linkage);
/* Linkage of a file-scope symbol (of a block-scope one, its entity's):
 * internal for `static`. */
anvil_linkage_t codegen_symbol_linkage(const mcc_symbol_t *sym);
/* Assembly name of a file-scope symbol (of a block-scope one, its
 * entity's; unique for internal linkage in a multi-file compilation);
 * `name` when the symbol has none. */
const char *codegen_link_name(const mcc_symbol_t *sym, const char *name);
/* The type of the object a variable symbol names: the symbol's own, except
 * that an array of unknown size takes the file-scope declaration's size
 * when a declaration of the translation unit gives one, so every reference
 * agrees with the one global. */
mcc_type_t *codegen_object_type(mcc_codegen_t *cg, const mcc_symbol_t *sym);
/* An expression's type as codegen lowers it: for a variable, the type of
 * the object it names (codegen_object_type). */
mcc_type_t *codegen_expr_object_type(mcc_codegen_t *cg, const mcc_ast_node_t *expr);

/* ============================================================
 * String Literal Management (codegen.c)
 * ============================================================ */

/* Find or create string literal */
anvil_value_t *codegen_get_string_literal(mcc_codegen_t *cg, const char *str);

/* ============================================================
 * Label Management (codegen.c)
 * ============================================================ */

/* Find or create label block */
anvil_block_t *codegen_get_label_block(mcc_codegen_t *cg, const char *name);
/* The entry of label `name` in cg->labels, created if new; SIZE_MAX on failure. */
size_t codegen_label_index(mcc_codegen_t *cg, const char *name);
/* The capacity a codegen table grows to from `current` (`initial` when
 * empty); false, reported, on overflow. */
bool codegen_next_capacity(mcc_codegen_t *cg, size_t current, size_t initial, size_t *next);

/* ============================================================
 * Block Management (codegen.c)
 * ============================================================ */

/* Set current block for code generation */
void codegen_set_current_block(mcc_codegen_t *cg, anvil_block_t *block);

/* Fixed-size automatic storage, created in the function's entry block so it
 * exists on every path (including jumps past its declaration). */
anvil_value_t *codegen_entry_alloca(mcc_codegen_t *cg, anvil_type_t *type,
                                    const char *name);
/* The same aligned to `align` (C11 _Alignas; 0: the type's alignment). */
anvil_value_t *codegen_entry_alloca_aligned(mcc_codegen_t *cg, anvil_type_t *type, size_t align, const char *name);
/* The alignment variable `var` takes when it has an _Alignas (0: none, its
 * type's). */
size_t codegen_object_alignment(mcc_ast_node_t *var);

/* Check if block has terminator */
bool codegen_block_has_terminator(mcc_codegen_t *cg);

/* ============================================================
 * Function Management (codegen.c)
 * ============================================================ */

/* Get or declare the function `sym` names (its entity, for a block-scope
 * declaration); *declared (when not NULL) receives the ANVIL type it was
 * declared with.  A first declaration takes the definition's type when
 * the unit defines the function, the type of the call `call` declaring an
 * unprototyped one, else the symbol's.  A standard library routine gets
 * the effects C fixes for it. */
anvil_func_t *codegen_get_or_declare_func(mcc_codegen_t *cg, mcc_symbol_t *sym, anvil_type_t *call, anvil_type_t **declared);

/* The standard routine an external function symbol declares (with its
 * standard shape, builtins on), or NULL. */
const char *codegen_library_routine_name(mcc_codegen_t *cg, const mcc_symbol_t *sym);

/* The memory routine a call of `sym` runs (builtins.h): a standard one
 * with its standard shape (builtins on), or a __builtin_ form, which must
 * have the routine's shape (*mismatch set otherwise); MCC_MEMORY_NONE for
 * any other function. */
mcc_memory_routine_t codegen_memory_routine_of(mcc_codegen_t *cg, const mcc_symbol_t *sym, bool *mismatch);
/* The block memory operation `routine` runs as, ANVIL_OP_NOP for none. */
anvil_op_t codegen_memory_operation(mcc_memory_routine_t routine);

/* Whether `callee` returns twice (setjmp and its kin): its caller's frame
 * must stay while the caller's other calls run (no tail calls). */
bool codegen_call_returns_twice(mcc_ast_node_t *callee);

/* ============================================================
 * Type Conversion (codegen_type.c)
 * ============================================================ */

/* Convert MCC type to ANVIL type */
anvil_type_t *codegen_type(mcc_codegen_t *cg, mcc_type_t *type);
/* A warning at `where` when a floating constant of `size` bytes cannot
 * hold `value` (C11 6.4.4p2 and 6.6p4 require a diagnostic; clang and GCC
 * warn): past the target format's largest magnitude, an infinity or NaN
 * under a format without them, or for a float past binary32's, which an
 * f32 constant holds (anvil_const_f32) whatever the target's format. */
void codegen_check_float_range(mcc_codegen_t *cg, double value, size_t size, mcc_location_t where);
/* A floating literal's value in its type (an f-suffixed one rounded to
 * float), with a warning when it is out of range (strtod's infinity: past
 * the host's double as well). */
double codegen_float_literal(mcc_codegen_t *cg, mcc_ast_node_t *literal);
bool codegen_type_is_record(mcc_type_t *type);
bool codegen_abi_plan(mcc_codegen_t *cg, mcc_type_t *type, bool is_return, anvil_abi_value_plan_t *plan);
/* True when the target lowers BYVAL/SRET aggregate parameters itself. */
bool codegen_abi_uses_param_attrs(mcc_codegen_t *cg);
anvil_value_t *codegen_abi_temporary(mcc_codegen_t *cg, mcc_type_t *type, size_t alignment);
anvil_value_t *codegen_abi_pack(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *pointer, const anvil_abi_value_plan_t *plan);
bool codegen_abi_unpack(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *value, anvil_value_t *pointer, const anvil_abi_value_plan_t *plan);
bool codegen_copy_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *source, anvil_value_t *destination, const anvil_memory_access_t *access);
/* Stores zero over every byte of an object (padding included). */
bool codegen_zero_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *destination);
anvil_type_t *codegen_param_type(mcc_codegen_t *cg, mcc_type_t *type);

/* Build an integer constant whose Anvil type matches `anvil_type`.
 * Used for inc/dec and codegen_to_bool so the generated IR has matched
 * operand widths instead of constant-folding to i32 always. */
anvil_value_t *codegen_const_int_for_type(mcc_codegen_t *cg, anvil_type_t *anvil_type, int64_t val);

/* Get sizeof for a type using ANVIL arch info for pointer size */

/* ============================================================
 * Expression Code Generation (codegen_expr.c)
 * ============================================================ */

/* Generate code for expression (returns value) */
anvil_value_t *codegen_expr(mcc_codegen_t *cg, mcc_ast_node_t *expr);

/* With -g: the instructions built next take `loc` (one without a file
 * changes nothing). */
void codegen_debug_loc(mcc_codegen_t *cg, mcc_location_t loc);

/* Debug information (codegen_debug.c), all of it nothing without -g: the
 * debug file of `loc` (0: none), the module's language and producer, the
 * debug type of a C type (NULL: not described), a function's type, a
 * local or parameter (`arg_no` from 1) in `storage` (an alloca), a global,
 * and the records completed at the end of the translation unit. */
unsigned codegen_debug_file(mcc_codegen_t *cg, mcc_location_t loc);
void codegen_debug_module(mcc_codegen_t *cg);
anvil_debug_type_t *codegen_debug_type(mcc_codegen_t *cg, mcc_type_t *type);
void codegen_debug_function(mcc_codegen_t *cg, anvil_func_t *func, mcc_type_t *type);
void codegen_debug_variable(mcc_codegen_t *cg, const char *name, mcc_type_t *type, anvil_value_t *storage, mcc_location_t loc, unsigned arg_no);
void codegen_debug_global(mcc_codegen_t *cg, const char *name, mcc_type_t *type, anvil_value_t *global, mcc_location_t loc);
void codegen_debug_finish(mcc_codegen_t *cg);
/* An enumeration's definition, which references to its tag show. */
void codegen_debug_enum_definition(mcc_codegen_t *cg, mcc_type_t *type);

/* Generate code for lvalue (returns pointer) */
anvil_value_t *codegen_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *expr);

/* Convert value to boolean (avoids redundant CMP_NE if already boolean) */
anvil_value_t *codegen_to_bool(mcc_codegen_t *cg, anvil_value_t *val);

/* What the declarations of `sym` say about `func` beyond its type: that it
 * does not return, that it rarely runs. */
void codegen_mark_function(mcc_codegen_t *cg, anvil_func_t *func, const mcc_symbol_t *sym);

/* After the conditional branch on `cond` ending the current block: the
 * hint __builtin_expect gives it (none when it says nothing). */
void codegen_branch_hint(mcc_codegen_t *cg, mcc_ast_node_t *cond);
/* The conditional branch ending the current block likely goes to its true
 * successor (`outcome` > 0) or its false one (< 0); 0 says nothing. */
void codegen_branch_expect(mcc_codegen_t *cg, int outcome);
/* Whether `expr` is a __builtin_expect call with a constant expected
 * value, and that value. */
bool codegen_expected_value(mcc_codegen_t *cg, mcc_ast_node_t *expr, int64_t *expected);
/* The value of integer constant expression `e` (mcc_eval_int_constant), an
 * unsigned one zero-extended to 64 bits (codegen_init.c). */
bool codegen_integer_constant(mcc_codegen_t *cg, mcc_ast_node_t *e, int64_t *out);

/* Convert a generated value to the exact ANVIL type implied by a C type. */
anvil_value_t *codegen_convert_value(mcc_codegen_t *cg,
                                     anvil_value_t *val,
                                     mcc_type_t *from,
                                     mcc_type_t *to,
                                     const char *name);

/* ============================================================
 * Statement Code Generation (codegen_stmt.c)
 * ============================================================ */

/* Generate code for any statement */
void codegen_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Generate code for compound statement */
void codegen_compound_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Generate code for if statement */
void codegen_if_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Generate code for while statement */
void codegen_while_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Generate code for do-while statement */
void codegen_do_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Generate code for for statement */
void codegen_for_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Generate code for switch statement */
void codegen_switch_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Destination block of a case/default label of the innermost switch. */
anvil_block_t *codegen_switch_label_block(mcc_codegen_t *cg,
                                          mcc_ast_node_t *label);

/* Merge block of the innermost switch, created on first use; NULL outside
 * a switch. */
anvil_block_t *codegen_switch_end_block(mcc_codegen_t *cg);

/* Generate code for return statement */
void codegen_return_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* ============================================================
 * Declaration Code Generation (codegen_decl.c)
 * ============================================================ */

/* Generate code for any declaration */
void codegen_decl(mcc_codegen_t *cg, mcc_ast_node_t *decl);

/* Generate code for function */
void codegen_func(mcc_codegen_t *cg, mcc_ast_node_t *func);

/* Generate code for global variable */
void codegen_global_var(mcc_codegen_t *cg, mcc_ast_node_t *var);

/* A const, non-volatile object (or array of them) is never written after
 * initialization, so the target may place it in read-only storage and fold
 * loads from its initializer. */
bool codegen_object_is_readonly(const mcc_type_t *type);
/* A first-class pointer to `object`: an ANVIL global is an addressable
 * memory object whose value type is the object's type, so its address is a
 * zero GEP of it, a block-scope static's included; any other value already
 * is one. */
anvil_value_t *codegen_object_address(mcc_codegen_t *cg, anvil_value_t *object);
/* The address of the object with static storage `symbol` names, in the
 * global of its entity (one per object, mcc_symbol_t.entity), as a pointer
 * to `symbol`'s own type (codegen_object_type): another declaration of the
 * object, the one whose initializer fixed the global's type or a
 * block-scope extern, may give it another compatible type, which lowers to
 * another type (int (*)() and the object's int (*)(int)).  `constant`: a
 * constant expression, for a static initializer; else an instruction's
 * value. */
anvil_value_t *codegen_global_address(mcc_codegen_t *cg, mcc_symbol_t *symbol, const char *name, bool constant);
/* Declares the global a file-scope object definition with an initializer
 * defines, with that definition's type, before any body or other
 * declaration refers to the object: the initializer fixes the type the
 * global stores. */
bool codegen_declare_initialized_global(mcc_codegen_t *cg, mcc_ast_node_t *var);

/* An object's value in memory, read or written without an alias class. */
anvil_value_t *codegen_load_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *pointer, const char *name);
bool codegen_store_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *value, anvil_value_t *pointer);
/* The same for the object an lvalue expression designates, with its class. */
anvil_value_t *codegen_load_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *lvalue, mcc_type_t *type, anvil_value_t *pointer, const char *name);
bool codegen_store_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *lvalue, mcc_type_t *type, anvil_value_t *value, anvil_value_t *pointer);
/* How an access to an object of `type` is made: volatile or not. */
anvil_memory_access_t codegen_memory_access(mcc_type_t *type);
/* The address of the record value or object `object` evaluates to. */
anvil_value_t *codegen_record_address(mcc_codegen_t *cg, mcc_ast_node_t *object);

/* ============================================================
 * Places and bit-fields (codegen_bitfield.c)
 * ============================================================ */

/* What an assignment writes: the object at `pointer`, or the bit-field
 * `bitfield` of the record of type `record` at `pointer`. */
typedef struct {
    anvil_value_t *pointer;
    const mcc_struct_field_t *bitfield;
    mcc_type_t *record;
    /* The lvalue expression designating it, whose type gives an access its
     * alias class (codegen_load_lvalue); NULL: no class. */
    mcc_ast_node_t *lvalue;
} codegen_place_t;

/* Evaluates the lvalue `expr` once. */
bool codegen_place(mcc_codegen_t *cg, mcc_ast_node_t *expr, codegen_place_t *place);
anvil_value_t *codegen_place_load(mcc_codegen_t *cg, mcc_type_t *type, const codegen_place_t *place, const char *name);
/* Stores `value`, of the place's type; returns what the place then holds
 * (a bit-field keeps the low bits of the value), NULL on failure. */
anvil_value_t *codegen_place_store(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *value, const codegen_place_t *place);
/* The address of member `field` (no bit-field) of a record of type `record`
 * at `pointer`. */
anvil_value_t *codegen_member_pointer(mcc_codegen_t *cg, mcc_type_t *record, anvil_value_t *pointer, const mcc_struct_field_t *field);
/* The one-field packed struct a member placed below its alignment lowers
 * to (mcc_struct_field.anvil_wrapped). */
anvil_type_t *codegen_member_wrapper(mcc_codegen_t *cg, const mcc_struct_field_t *field);
/* Writes the low bits of `value` into the bytes of `field`'s storage
 * (mcc_struct_field.storage_offset on), as the target lays them out. */
void codegen_bitfield_bytes(mcc_codegen_t *cg, const mcc_struct_field_t *field, uint64_t value, uint8_t *storage);

/* ============================================================
 * Variable-Length Arrays (codegen_vla.c)
 * ============================================================ */

/* Element type left after stripping every array dimension. */
mcc_type_t *codegen_vla_innermost(mcc_type_t *type);
/* Evaluates and records the runtime dimensions of `type` (through pointers
 * for adjusted parameters). */
bool codegen_vla_bind(mcc_codegen_t *cg, mcc_type_t *type);
/* Number of innermost elements in an object of `type`, as a size_t value. */
anvil_value_t *codegen_vla_element_count(mcc_codegen_t *cg, mcc_type_t *type);
/* Pointer to the first element of a VLA object (array-to-pointer decay). */
anvil_value_t *codegen_vla_decay(mcc_codegen_t *cg, mcc_type_t *array,
                                 anvil_value_t *object);
/* Address of base[index] for elements of `element` type, where an element
 * has a runtime size or lives in an array that does. */
anvil_value_t *codegen_vla_subscript(mcc_codegen_t *cg, mcc_type_t *element,
                                     anvil_value_t *base, mcc_ast_node_t *index);
/* Saves the stack extent before the allocation of the variable-length
 * array `decl` declares, which comes into scope. */
bool codegen_vla_enter(mcc_codegen_t *cg, const mcc_ast_node_t *decl);
/* Releases, where control goes on, the arrays in scope past the first
 * `depth` (a jump leaving them; they stay in scope for the code after). */
void codegen_vla_unwind(mcc_codegen_t *cg, size_t depth);
/* The end of a scope: releases the arrays past the first `depth`, which
 * leave scope. */
void codegen_vla_leave(mcc_codegen_t *cg, size_t depth);
/* goto `label`, releasing the arrays it leaves the scope of. */
void codegen_vla_goto(mcc_codegen_t *cg, const char *label, mcc_location_t location);
/* Reports a jump at `location` into the scope of array `decl`. */
void codegen_vla_jump_error(mcc_codegen_t *cg, mcc_location_t location, const mcc_ast_node_t *decl);
/* `label` reached: the arrays in scope there, for the jumps to it. */
void codegen_vla_label(mcc_codegen_t *cg, const char *label);
/* The function's end: completes jumps to labels it never defines. */
void codegen_vla_finish(mcc_codegen_t *cg);
/* pointer +/- delta elements (delta is any integer value), scaling by the
 * runtime size of a variably modified pointee. */
anvil_value_t *codegen_pointer_offset(mcc_codegen_t *cg, mcc_type_t *pointer_type,
                                      anvil_value_t *pointer, anvil_value_t *delta,
                                      bool subtract);
/* lhs - rhs in elements of the pointee (ptrdiff_t-sized result). */
anvil_value_t *codegen_pointer_diff(mcc_codegen_t *cg, mcc_type_t *pointer_type,
                                    anvil_value_t *lhs, anvil_value_t *rhs);

/* ============================================================
 * Object Initialization (codegen_init.c)
 * ============================================================ */

/* Initializes an object with automatic storage at `destination`. */
bool codegen_init_object(mcc_codegen_t *cg, mcc_type_t *type,
                         anvil_value_t *destination, mcc_ast_node_t *init);

/* Builds the constant for an object with static storage; NULL `init`
 * yields zero.  Reports a diagnostic and returns NULL when an element is
 * not a supported constant. */
anvil_value_t *codegen_const_initializer(mcc_codegen_t *cg, mcc_type_t *type,
                                         mcc_ast_node_t *init);

#endif /* MCC_CODEGEN_INTERNAL_H */
