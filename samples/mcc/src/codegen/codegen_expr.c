/*
 * MCC - Micro C Compiler
 * Code Generator - Expression Generation
 * 
 * This file handles code generation for all expression types.
 */

#include "codegen_internal.h"
#include "builtins.h"
#include "target.h"
#include <limits.h>

anvil_memory_access_t codegen_memory_access(mcc_type_t *type)
{
    anvil_memory_access_t access = { 0 };
    while (type)
    {
        access.is_volatile |= (type->qualifiers & QUAL_VOLATILE) != 0;
        if (type->kind != TYPE_TYPEDEF)
            break;

        type = type->data.typedef_ref.underlying;
    }

    return access;
}

/* The class of a scalar object of `type` (MCC_ALIAS_CLASS_COUNT: none). */
static mcc_alias_class_t alias_class_kind(mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    size_t size = type ? mcc_type_sizeof(type) : 0;
    switch (type ? type->kind : TYPE_VOID)
    {
    case TYPE_BOOL:
        return MCC_ALIAS_BOOL;
    case TYPE_SHORT:
    case TYPE_INT:
    case TYPE_LONG:
    case TYPE_LONG_LONG:
    case TYPE_ENUM:
        return size == 2 ? MCC_ALIAS_INT2 : size == 4 ? MCC_ALIAS_INT4 : size == 8 ? MCC_ALIAS_INT8 : MCC_ALIAS_CLASS_COUNT;
    case TYPE_FLOAT:
    case TYPE_DOUBLE:
    case TYPE_LONG_DOUBLE:
        return size == 4 ? MCC_ALIAS_FLOAT4 : size == 8 ? MCC_ALIAS_FLOAT8 : MCC_ALIAS_FLOAT_WIDE;
    case TYPE_POINTER:
        return MCC_ALIAS_POINTER;
    default:
        return MCC_ALIAS_CLASS_COUNT;
    }
}

/* Whether member `name` of `record` lies in a union, the record itself or
 * an anonymous one on the way to it. */
static bool member_in_union(mcc_type_t *record, const char *name)
{
    record = mcc_type_through_typedefs(record);
    if (!record || record->kind == TYPE_UNION)
        return true;
    for (mcc_struct_field_t *field = record->data.record.fields; field; field = field->next)
    {
        if (field->name && strcmp(field->name, name) == 0)
            return false;
        if (!field->name && field->type && mcc_type_is_record(field->type) && mcc_type_find_field(field->type, name))
            return member_in_union(field->type, name);
    }
    return true;
}

/* Whether the lvalue names a union's member, through member and array
 * element selections: C lets a program read the bytes another member
 * stored there (type punning through a union). */
static bool through_union(const mcc_ast_node_t *lvalue)
{
    for (const mcc_ast_node_t *node = lvalue; node;)
    {
        if (node->kind == AST_MEMBER_EXPR)
        {
            mcc_type_t *record = node->data.member_expr.object->type;
            bool arrow = node->data.member_expr.is_arrow;
            if (arrow)
            {
                record = mcc_type_through_typedefs(record);
                record = record && record->kind == TYPE_POINTER ? record->data.pointer.pointee : NULL;
            }
            if (member_in_union(record, node->data.member_expr.member))
                return true;
            if (arrow)
                return false;
            node = node->data.member_expr.object;
        }
        else if (node->kind == AST_SUBSCRIPT_EXPR)
        {
            mcc_type_t *array = mcc_type_through_typedefs(node->data.subscript_expr.array->type);
            if (!array || array->kind != TYPE_ARRAY)
                return false;
            node = node->data.subscript_expr.array;
        }
        else
        {
            return false;
        }
    }
    return false;
}

/* The alias class of an access of `type` through `lvalue` (C's effective
 * type rules unless -fno-strict-aliasing): none for character types,
 * aggregates and a union's members. */
static const anvil_alias_class_t *codegen_alias_class(mcc_codegen_t *cg, mcc_ast_node_t *lvalue, mcc_type_t *type)
{
    static const char *const names[MCC_ALIAS_CLASS_COUNT] = {
        [MCC_ALIAS_BOOL] = "_Bool",     [MCC_ALIAS_INT2] = "int16",     [MCC_ALIAS_INT4] = "int32",
        [MCC_ALIAS_INT8] = "int64",     [MCC_ALIAS_FLOAT4] = "float32", [MCC_ALIAS_FLOAT8] = "float64",
        [MCC_ALIAS_FLOAT_WIDE] = "float.wide", [MCC_ALIAS_POINTER] = "pointer",
    };
    mcc_alias_class_t kind = alias_class_kind(type);
    if (cg->mcc_ctx->options.no_strict_aliasing || kind == MCC_ALIAS_CLASS_COUNT || through_union(lvalue))
        return NULL;
    if (!cg->alias_root)
        cg->alias_root = anvil_alias_class_create(cg->anvil_ctx, NULL, "c.object");
    if (cg->alias_root && !cg->alias_classes[kind])
        cg->alias_classes[kind] = anvil_alias_class_create(cg->anvil_ctx, cg->alias_root, names[kind]);
    if (!cg->alias_classes[kind])
        mcc_error(cg->mcc_ctx, "failed to create alias class %s: %s", names[kind], anvil_ctx_get_error(cg->anvil_ctx));
    return cg->alias_classes[kind];
}

anvil_value_t *codegen_object_address(mcc_codegen_t *cg, anvil_value_t *object)
{
    if (!object || !anvil_value_is_global(object))
        return object;
    anvil_value_t *zero = anvil_const_i64(cg->anvil_ctx, 0);
    return anvil_build_gep(cg->anvil_ctx, anvil_value_get_type(object), object, &zero, 1, "global.addr");
}

static anvil_value_t *load_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *pointer, const char *name,
                                  const anvil_alias_class_t *alias_class)
{
    mcc_type_t *object_type = mcc_type_through_typedefs(type);

    if (object_type && object_type->kind == TYPE_ARRAY && mcc_type_has_vla(object_type))
        return codegen_vla_decay(cg, object_type, pointer);

    if (object_type && object_type->kind == TYPE_ARRAY)
    {
        anvil_value_t *indices[] = { anvil_const_i64(cg->anvil_ctx, 0), anvil_const_i64(cg->anvil_ctx, 0) };
        return anvil_build_gep(cg->anvil_ctx, codegen_type(cg, object_type), pointer, indices, 2, "array.decay");
    }

    anvil_memory_access_t access = codegen_memory_access(type);
    access.alias_class = alias_class;
    if (codegen_type_is_record(type))
    {
        if (!access.is_volatile)
            return pointer;

        anvil_value_t *copy = codegen_entry_alloca(cg, codegen_type(cg, type), "volatile.object");
        return codegen_copy_object(cg, type, pointer, copy, &access) ? copy : NULL;
    }

    return anvil_build_load_ex(cg->anvil_ctx, codegen_type(cg, type), pointer, &access, name);
}

static bool store_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *value, anvil_value_t *pointer, const anvil_alias_class_t *alias_class)
{
    anvil_memory_access_t access = codegen_memory_access(type);
    access.alias_class = alias_class;
    if (codegen_type_is_record(type))
        return codegen_copy_object(cg, type, value, pointer, &access);

    return anvil_build_store_ex(cg->anvil_ctx, value, pointer, &access);
}

anvil_value_t *codegen_load_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *pointer, const char *name)
{
    return load_object(cg, type, pointer, name, NULL);
}

bool codegen_store_object(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *value, anvil_value_t *pointer)
{
    return store_object(cg, type, value, pointer, NULL);
}

anvil_value_t *codegen_load_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *lvalue, mcc_type_t *type, anvil_value_t *pointer, const char *name)
{
    return load_object(cg, type, pointer, name, codegen_alias_class(cg, lvalue, type));
}

bool codegen_store_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *lvalue, mcc_type_t *type, anvil_value_t *value, anvil_value_t *pointer)
{
    return store_object(cg, type, value, pointer, codegen_alias_class(cg, lvalue, type));
}

static mcc_type_t *codegen_decay_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    if (!type) return NULL;
    return mcc_type_decay(cg->types, type);
}

static mcc_type_t *codegen_default_arg_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    type = codegen_decay_type(cg, type);
    if (!type) return NULL;
    if (mcc_type_is_integer(type)) {
        return mcc_type_promote(cg->types, type);
    }
    if (type->kind == TYPE_FLOAT) {
        return mcc_type_double(cg->types);
    }
    return type;
}

static anvil_type_t *codegen_uintptr_type(mcc_codegen_t *cg)
{
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(cg->anvil_ctx);
    return arch && arch->ptr_size == 4
        ? anvil_type_u32(cg->anvil_ctx)
        : anvil_type_u64(cg->anvil_ctx);
}

static mcc_type_t *codegen_callee_function_type(mcc_ast_node_t *func_expr)
{
    mcc_type_t *type = func_expr ? mcc_type_through_typedefs(func_expr->type) : NULL;
    if (type && type->kind == TYPE_POINTER) {
        type = mcc_type_through_typedefs(type->data.pointer.pointee);
    }
    return type && type->kind == TYPE_FUNCTION ? type : NULL;
}

/* The type a call of the unprototyped `function` passes its arguments by:
 * each one, after the default argument promotions (C11 6.5.2.2p6), as a
 * named parameter of the promoted type. */
static mcc_type_t *codegen_unprototyped_call_type(mcc_codegen_t *cg, mcc_ast_node_t *expr, mcc_type_t *function)
{
    size_t count = expr->data.call_expr.num_args;
    if (count > INT_MAX) {
        mcc_error_at(cg->mcc_ctx, expr->location, "too many call arguments");
        return NULL;
    }
    mcc_func_param_t *params = NULL;
    mcc_func_param_t **tail = &params;
    for (size_t i = 0; i < count; i++) {
        mcc_func_param_t *param = mcc_alloc(cg->mcc_ctx, sizeof(*param));
        if (!param)
            return NULL;
        param->type = codegen_default_arg_type(cg, expr->data.call_expr.args[i]->type);
        if (!param->type)
            return NULL;
        *tail = param;
        tail = &param->next;
    }
    return mcc_type_function(cg->types, function->data.function.return_type, params, (int)count, false);
}

/* The address of the function `callee` designates as a pointer to the
 * ANVIL function type `call`, for a call of that type or a designator of
 * it.  A function symbol gives its function, a direct call when the
 * function was declared with that type (another declaration of it, or a
 * call without a prototype, may have a different one) and else a bitcast
 * of it to a pointer to `call`, an indirect call.  Another callee is its
 * value, cast the same way for a call without a prototype
 * (`unprototyped`). */
static anvil_value_t *codegen_callee(mcc_codegen_t *cg, mcc_ast_node_t *callee, anvil_type_t *call, bool unprototyped)
{
    mcc_symbol_t *symbol = callee->kind == AST_IDENT_EXPR ? callee->data.ident_expr.symbol : NULL;
    anvil_value_t *function = NULL;
    anvil_type_t *declared = NULL;
    if (symbol && symbol->kind == SYM_FUNC) {
        anvil_func_t *declaration = codegen_get_or_declare_func(cg, symbol, call, &declared);
        function = declaration ? anvil_func_get_value(declaration) : NULL;
        if (function && anvil_types_equal(declared, call))
            return function;
    } else {
        function = codegen_expr(cg, callee);
        if (!unprototyped)
            return function;
    }
    anvil_type_t *pointer = function ? anvil_type_ptr(cg->anvil_ctx, call) : NULL;
    if (!pointer)
        return NULL;
    if (anvil_types_equal(anvil_value_get_type(function), pointer))
        return function;
    return anvil_build_bitcast(cg->anvil_ctx, function, pointer, "callee.cast");
}

/* A function designator is the function's address with the designator's
 * type (the one its declaration had where it appears), though the function
 * was declared with another: an unprototyped call's, or another
 * declaration's. */
static anvil_value_t *codegen_function_designator(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    mcc_symbol_t *symbol = expr->data.ident_expr.symbol;
    anvil_type_t *type = codegen_type(cg, expr->type ? expr->type : symbol->type);
    return type ? codegen_callee(cg, expr, type, false) : NULL;
}

anvil_value_t *codegen_global_address(mcc_codegen_t *cg, mcc_symbol_t *symbol, const char *name, bool constant)
{
    const mcc_symbol_t *object = mcc_symbol_entity(symbol);
    anvil_type_t *type = codegen_type(cg, codegen_object_type(cg, object));
    anvil_value_t *global = type ? codegen_get_or_add_global(cg, codegen_link_name(symbol, name), type, codegen_symbol_linkage(symbol)) : NULL;
    anvil_type_t *own = global ? codegen_type(cg, codegen_object_type(cg, symbol)) : NULL;
    if (!own)
        return NULL;
    bool same = anvil_types_equal(own, anvil_value_get_type(global));
    anvil_type_t *pointer = same ? NULL : anvil_type_ptr(cg->anvil_ctx, own);
    if (constant) {
        anvil_value_t *address = anvil_const_symbol_addr(global);
        return pointer && address ? anvil_const_ptr_cast(address, pointer) : address;
    }
    if (same)
        return global;
    anvil_value_t *address = pointer ? codegen_object_address(cg, global) : NULL;
    return address ? anvil_build_bitcast(cg->anvil_ctx, address, pointer, "extern.cast") : NULL;
}

/* A call of a standard library routine whose computation is an ANVIL
 * operation: the names are reserved (C11 7.1.3), so unless builtins are off
 * the call may run as that operation, where the target has it.  C asks
 * sqrt to report a domain error through errno (math_errhandling), for an
 * argument below zero (C11 7.12.7.5; a NaN or -0.0 is none): that rare case
 * still calls the library, and an argument the optimizer proves is never
 * below zero (a sum of squares) needs no test.
 * False when `expr` is not such a call; *result is NULL on error. */
static bool codegen_math_routine(mcc_codegen_t *cg, mcc_ast_node_t *expr, anvil_value_t **result)
{
    static const struct {
        const char *name;
        anvil_op_t operation;
    } routines[] = {
        {"sqrt", ANVIL_OP_FSQRT},
        {"sqrtf", ANVIL_OP_FSQRT},
    };
    mcc_ast_node_t *callee = expr->data.call_expr.func;
    const mcc_symbol_t *symbol = callee && callee->kind == AST_IDENT_EXPR ? callee->data.ident_expr.symbol : NULL;
    const char *name = symbol && symbol->kind == SYM_FUNC ? codegen_library_routine_name(cg, symbol) : NULL;
    mcc_type_t *function = codegen_callee_function_type(callee);
    size_t routine = 0;
    while (name && routine < sizeof(routines) / sizeof(routines[0]) && strcmp(routines[routine].name, name) != 0)
        routine++;
    if (!name || !function || function->data.function.is_oldstyle || routine == sizeof(routines) / sizeof(routines[0]) ||
        expr->data.call_expr.num_args != 1)
        return false;
    mcc_type_t *returned = mcc_type_through_typedefs(function->data.function.return_type);
    mcc_type_t *parameter = mcc_type_through_typedefs(function->data.function.params->type);
    anvil_type_t *type = codegen_type(cg, returned);
    if (!type || !anvil_vector_shape_cost(cg->anvil_ctx, routines[routine].operation, type, ANVIL_VECTOR_SHAPE_SCALAR))
        return false;

    mcc_ast_node_t *argument_node = expr->data.call_expr.args[0];
    anvil_value_t *argument = codegen_convert_value(cg, codegen_expr(cg, argument_node), argument_node->type, parameter, "math.arg");
    anvil_value_t *value = argument ? anvil_build_fsqrt(cg->anvil_ctx, argument, "math.value") : NULL;
    *result = value;
    if (!value || cg->mcc_ctx->options.no_math_errno)
        return true;

    int id = cg->label_counter++;
    char library_name[32], end_name[32];
    snprintf(library_name, sizeof(library_name), "math%d.library", id);
    snprintf(end_name, sizeof(end_name), "math%d.end", id);
    anvil_block_t *library = anvil_block_create(cg->current_func, library_name);
    anvil_block_t *end = anvil_block_create(cg->current_func, end_name);
    anvil_block_set_cold(library, true);
    anvil_value_t *slot = codegen_entry_alloca(cg, type, "math.result");
    anvil_value_t *zero = anvil_const_zero(cg->anvil_ctx, anvil_value_get_type(argument));
    anvil_value_t *domain = zero ? anvil_build_fcmp(cg->anvil_ctx, ANVIL_FCMP_OLT, argument, zero, "math.domain") : NULL;
    anvil_type_t *routine_type = codegen_type(cg, function);
    anvil_value_t *routine_address = routine_type ? codegen_callee(cg, callee, routine_type, false) : NULL;
    anvil_value_t *library_value = NULL;
    *result = NULL;
    if (!library || !end || !slot || !domain || !routine_address || !anvil_build_store(cg->anvil_ctx, value, slot) ||
        !anvil_build_br_cond(cg->anvil_ctx, domain, library, end))
        return true;
    codegen_set_current_block(cg, library);
    if (!anvil_build_call_checked(cg->anvil_ctx, routine_address, &argument, 1, "math.call", &library_value) ||
        !anvil_build_store(cg->anvil_ctx, library_value, slot) || !anvil_build_br(cg->anvil_ctx, end))
        return true;
    codegen_set_current_block(cg, end);
    *result = anvil_build_load(cg->anvil_ctx, type, slot, "math.result");
    return true;
}

/* A call of memcpy, memmove, memset or memcmp (with the standard shape,
 * builtins on), or of their __builtin_ forms (always): ANVIL's block memory
 * operation, which expands small and known sizes inline and calls the
 * routine for the others.  False when `expr` is not such a call; *result is
 * NULL on error. */
static bool codegen_memory_routine(mcc_codegen_t *cg, mcc_ast_node_t *expr, anvil_value_t **result)
{
    enum { MEMORY_ARGUMENTS = 3 };
    mcc_ast_node_t *callee = expr->data.call_expr.func;
    const mcc_symbol_t *symbol = callee && callee->kind == AST_IDENT_EXPR ? callee->data.ident_expr.symbol : NULL;
    if (!symbol || symbol->kind != SYM_FUNC)
        return false;
    bool mismatch;
    anvil_op_t operation = codegen_memory_operation(codegen_memory_routine_of(cg, symbol, &mismatch));
    mcc_type_t *function = codegen_callee_function_type(callee);
    if (mismatch) {
        *result = NULL;
        mcc_error_at(cg->mcc_ctx, expr->location, "%s is declared with another prototype than the builtin's", symbol->name);
        return true;
    }
    if (operation == ANVIL_OP_NOP || !function)
        return false;
    *result = NULL;
    if (expr->data.call_expr.num_args != MEMORY_ARGUMENTS || function->data.function.num_params != MEMORY_ARGUMENTS) {
        mcc_error_at(cg->mcc_ctx, expr->location, "%s takes three operands", symbol->name);
        return true;
    }

    anvil_value_t *arguments[MEMORY_ARGUMENTS];
    mcc_type_t *types[MEMORY_ARGUMENTS];
    mcc_func_param_t *param = function->data.function.params;
    for (size_t i = 0; i < MEMORY_ARGUMENTS; i++, param = param->next) {
        mcc_ast_node_t *node = expr->data.call_expr.args[i];
        types[i] = param->type;
        arguments[i] = codegen_convert_value(cg, codegen_expr(cg, node), node->type, types[i], "memory.arg");
        if (!arguments[i])
            return true;
    }
    anvil_ctx_t *ctx = cg->anvil_ctx;
    mcc_type_t *returned = function->data.function.return_type;
    bool built = false;
    switch (operation) {
    case ANVIL_OP_MEM_COPY:
        built = anvil_build_mem_copy(ctx, arguments[0], arguments[1], arguments[2], NULL);
        break;
    case ANVIL_OP_MEM_MOVE:
        built = anvil_build_mem_move(ctx, arguments[0], arguments[1], arguments[2], NULL);
        break;
    case ANVIL_OP_MEM_FILL: {
        /* memset stores the value converted to unsigned char (C11 7.24.6.1). */
        anvil_value_t *byte = codegen_convert_value(cg, arguments[1], types[1], mcc_type_uchar(cg->types), "memory.byte");
        built = byte && anvil_build_mem_fill(ctx, arguments[0], byte, arguments[2], NULL);
        break;
    }
    default: {
        anvil_value_t *order = anvil_build_mem_compare(ctx, arguments[0], arguments[1], arguments[2], NULL, "memory.order");
        if (!order)
            mcc_error_at(cg->mcc_ctx, expr->location, "%s: %s", symbol->name, anvil_ctx_get_error(ctx));
        *result = order ? codegen_convert_value(cg, order, mcc_type_int(cg->types), returned, "memory.result") : NULL;
        return true;
    }
    }
    if (!built) {
        mcc_error_at(cg->mcc_ctx, expr->location, "%s: %s", symbol->name, anvil_ctx_get_error(ctx));
        return true;
    }
    /* memcpy, memmove and memset return their first argument. */
    *result = codegen_convert_value(cg, arguments[0], types[0], returned, "memory.result");
    return true;
}

/* The builtin `call` calls (builtins.h), or NULL. */
static const mcc_builtin_t *codegen_called_builtin(const mcc_ast_node_t *call)
{
    const mcc_ast_node_t *callee = call->data.call_expr.func;
    const mcc_symbol_t *symbol = callee && callee->kind == AST_IDENT_EXPR ? callee->data.ident_expr.symbol : NULL;
    return symbol && symbol->kind == SYM_FUNC ? mcc_builtin_find(symbol->name) : NULL;
}

/* A call of one of GCC's builtins (builtins.h): the ANVIL operation on
 * its operand converted to the operand type (__builtin_expect: the operand
 * itself), then converted to the result type.  C leaves __builtin_clz and
 * __builtin_ctz of zero undefined; ANVIL defines them (the width).  False
 * when `expr` is not such a call; *result is NULL on error. */
static bool codegen_builtin(mcc_codegen_t *cg, mcc_ast_node_t *expr, anvil_value_t **result)
{
    const mcc_builtin_t *builtin = codegen_called_builtin(expr);
    if (!builtin)
        return false;
    *result = NULL;
    if (expr->data.call_expr.num_args != mcc_builtin_arity(builtin)) {
        mcc_error_at(cg->mcc_ctx, expr->location, "%s takes %zu operand%s", builtin->name, mcc_builtin_arity(builtin),
                     mcc_builtin_arity(builtin) == 1 ? "" : "s");
        return true;
    }
    mcc_type_t *operand_type = mcc_builtin_operand_type(cg->types, builtin);
    mcc_ast_node_t *argument_node = expr->data.call_expr.args[0];
    anvil_value_t *operand = codegen_convert_value(cg, codegen_expr(cg, argument_node), argument_node->type, operand_type, "bits.operand");
    anvil_value_t *value = NULL;
    /* __builtin_expect's expected value only steers the branch testing it
     * (codegen_branch_hint); it is evaluated for its effects. */
    if (operand && builtin->kind == MCC_BUILTIN_EXPECT && !codegen_expr(cg, expr->data.call_expr.args[1]))
        operand = NULL;
    if (operand) {
        switch (builtin->kind) {
        case MCC_BUILTIN_POPCOUNT:
            value = anvil_build_ctpop(cg->anvil_ctx, operand, "bits.ctpop");
            break;
        case MCC_BUILTIN_CLZ:
            value = anvil_build_ctlz(cg->anvil_ctx, operand, "bits.ctlz");
            break;
        case MCC_BUILTIN_CTZ:
            value = anvil_build_cttz(cg->anvil_ctx, operand, "bits.cttz");
            break;
        case MCC_BUILTIN_BSWAP:
            value = anvil_build_bswap(cg->anvil_ctx, operand, "bits.bswap");
            break;
        case MCC_BUILTIN_EXPECT:
            value = operand;
            break;
        }
    }
    *result = value ? codegen_convert_value(cg, value, operand_type, expr->type, "bits.result") : NULL;
    return true;
}

/* `expr` without the casts that keep an integer's value (to an integer
 * type no narrower). */
static mcc_ast_node_t *codegen_value_kept(mcc_ast_node_t *expr)
{
    while (expr && expr->kind == AST_CAST_EXPR) {
        mcc_ast_node_t *inner = expr->data.cast_expr.expr;
        mcc_type_t *to = expr->type, *from = inner ? inner->type : NULL;
        if (!to || !from || to->kind == TYPE_BOOL || !mcc_type_is_integer(to) || !mcc_type_is_integer(from) ||
            mcc_type_sizeof(to) < mcc_type_sizeof(from))
            break;
        expr = inner;
    }
    return expr;
}

/* +1 when `cond` is expected true (__builtin_expect), -1 false, 0 when
 * nothing is known: the call's expected value as the condition, or
 * compared for equality with a constant, or negated; `a && b` true when
 * both are, false when either is, and `a || b` the other way round. */
static int codegen_expected_outcome(mcc_codegen_t *cg, mcc_ast_node_t *cond)
{
    cond = codegen_value_kept(cond);
    if (!cond)
        return 0;
    if (cond->kind == AST_UNARY_EXPR && cond->data.unary_expr.op == UNOP_NOT)
        return -codegen_expected_outcome(cg, cond->data.unary_expr.operand);
    if (cond->kind == AST_BINARY_EXPR && (cond->data.binary_expr.op == BINOP_AND || cond->data.binary_expr.op == BINOP_OR)) {
        int left = codegen_expected_outcome(cg, cond->data.binary_expr.lhs), right = codegen_expected_outcome(cg, cond->data.binary_expr.rhs);
        int decides = cond->data.binary_expr.op == BINOP_AND ? -1 : 1;
        if (left == decides || right == decides)
            return decides;
        return left == -decides && right == -decides ? -decides : 0;
    }
    int64_t constant;
    if (cond->kind == AST_BINARY_EXPR && (cond->data.binary_expr.op == BINOP_EQ || cond->data.binary_expr.op == BINOP_NE)) {
        mcc_ast_node_t *call = cond->data.binary_expr.lhs, *other = cond->data.binary_expr.rhs;
        if (!codegen_integer_constant(cg, other, &constant)) {
            call = cond->data.binary_expr.rhs;
            other = cond->data.binary_expr.lhs;
        }
        int64_t expected;
        if (!codegen_integer_constant(cg, other, &constant) || !codegen_expected_value(cg, call, &expected) || !call->type || !other->type)
            return 0;
        /* Compared as C compares them, in their common type. */
        mcc_type_t *common = mcc_type_common(cg->types, call->type, other->type);
        bool equal = mcc_type_wrap_value(common, expected) == mcc_type_wrap_value(common, mcc_type_wrap_value(other->type, constant));
        return equal == (cond->data.binary_expr.op == BINOP_EQ) ? 1 : -1;
    }
    return codegen_expected_value(cg, cond, &constant) ? (constant ? 1 : -1) : 0;
}

bool codegen_expected_value(mcc_codegen_t *cg, mcc_ast_node_t *expr, int64_t *expected)
{
    expr = codegen_value_kept(expr);
    if (!expr || expr->kind != AST_CALL_EXPR || expr->data.call_expr.num_args != 2)
        return false;
    const mcc_builtin_t *builtin = codegen_called_builtin(expr);
    if (!builtin || builtin->kind != MCC_BUILTIN_EXPECT || !codegen_integer_constant(cg, expr->data.call_expr.args[1], expected))
        return false;
    /* The value __builtin_expect returns, of its result type (long). */
    *expected = mcc_type_wrap_value(expr->type, *expected);
    return true;
}

void codegen_branch_expect(mcc_codegen_t *cg, int outcome)
{
    if (outcome && cg->current_block)
        anvil_block_set_branch_hint(cg->current_block, outcome > 0 ? 0 : 1, ANVIL_BRANCH_LIKELY);
}

void codegen_branch_hint(mcc_codegen_t *cg, mcc_ast_node_t *cond)
{
    codegen_branch_expect(cg, codegen_expected_outcome(cg, cond));
}

/* NULL for a `what` left without code: reported unless an error since
 * `errors` explains it, so that no store or address is skipped silently. */
static anvil_value_t *codegen_report_unimplemented(mcc_codegen_t *cg, int errors, mcc_ast_node_t *expr, const char *what)
{
    if (mcc_reported_error_count(cg->mcc_ctx) == errors)
        mcc_error_at(cg->mcc_ctx, expr->location, "code generation is not implemented for this %s", what);
    return NULL;
}

anvil_value_t *codegen_record_address(mcc_codegen_t *cg, mcc_ast_node_t *object)
{
    switch (object->kind)
    {
    case AST_IDENT_EXPR:
    case AST_MEMBER_EXPR:
    case AST_SUBSCRIPT_EXPR:
    case AST_COMPOUND_LIT:
        return codegen_lvalue(cg, object);
    case AST_UNARY_EXPR:
        if (object->data.unary_expr.op == UNOP_DEREF)
            return codegen_lvalue(cg, object);

        break;
    default:
        break;
    }

    /* Returned/conditional aggregate values live in temporaries. Addressable
     * objects keep their own storage, including volatile member assignments. */
    return codegen_expr(cg, object);
}

static anvil_value_t *codegen_const_int_for_mcc_type(mcc_codegen_t *cg,
                                                     mcc_type_t *type,
                                                     int64_t val)
{
    type = mcc_type_through_typedefs(type);
    if (!type) {
        mcc_error(cg->mcc_ctx,
                  "cannot emit an integer constant without a resolved C type");
        return NULL;
    }

    switch (type->kind) {
        case TYPE_BOOL:
            return anvil_const_i1(cg->anvil_ctx, val != 0);
        case TYPE_CHAR:
            return type->is_unsigned
                ? anvil_const_u8(cg->anvil_ctx, (uint8_t)val)
                : anvil_const_i8(cg->anvil_ctx, (int8_t)val);
        case TYPE_SHORT:
            return type->is_unsigned
                ? anvil_const_u16(cg->anvil_ctx, (uint16_t)val)
                : anvil_const_i16(cg->anvil_ctx, (int16_t)val);
        case TYPE_INT:
        case TYPE_ENUM:
            return type->is_unsigned
                ? anvil_const_u32(cg->anvil_ctx, (uint32_t)val)
                : anvil_const_i32(cg->anvil_ctx, (int32_t)val);
        case TYPE_LONG: {
            size_t sz = mcc_type_sizeof(type);
            if (sz == 8) {
                return type->is_unsigned
                    ? anvil_const_u64(cg->anvil_ctx, (uint64_t)val)
                    : anvil_const_i64(cg->anvil_ctx, val);
            }
            return type->is_unsigned
                ? anvil_const_u32(cg->anvil_ctx, (uint32_t)val)
                : anvil_const_i32(cg->anvil_ctx, (int32_t)val);
        }
        case TYPE_LONG_LONG:
            return type->is_unsigned
                ? anvil_const_u64(cg->anvil_ctx, (uint64_t)val)
                : anvil_const_i64(cg->anvil_ctx, val);
        default:
            mcc_error(cg->mcc_ctx,
                      "cannot emit integer constant for type '%s'",
                      mcc_type_kind_name(type->kind));
            return NULL;
    }
}

anvil_value_t *codegen_convert_value(mcc_codegen_t *cg,
                                     anvil_value_t *val,
                                     mcc_type_t *from,
                                     mcc_type_t *to,
                                     const char *name)
{
    if (!val) return NULL;
    from = codegen_decay_type(cg, from);
    to = codegen_decay_type(cg, to);
    /* Do not return solely because the C types compare equal.  Some IR
     * producers (notably comparisons) intentionally describe their i1
     * result with the C type it will eventually acquire.  The actual Anvil
     * source type is authoritative for deciding whether a cast is needed. */
    if (!from || !to) return val;

    /* The operand has already been evaluated. A cast to void only discards
     * its value, preserving volatile accesses and other side effects. */
    if (to->kind == TYPE_VOID)
        return val;

    anvil_type_t *dst = codegen_type(cg, to);
    anvil_type_t *src = anvil_value_get_type(val);
    const char *cast_name = name ? name : "cast";

    /* C conversion to _Bool is truth comparison, never low-bit truncation. */
    if (to->kind == TYPE_BOOL) {
        if (anvil_type_is_bool(src)) return val;
        if (mcc_type_is_floating(from)) {
            anvil_value_t *zero = anvil_type_size(src) == 4
                ? anvil_const_f32(cg->anvil_ctx, 0.0f)
                : anvil_const_f64(cg->anvil_ctx, 0.0);
            return anvil_build_fcmp(cg->anvil_ctx, ANVIL_FCMP_UNE,
                                    val, zero, cast_name);
        }
        anvil_value_t *zero = anvil_type_is_pointer(src)
            ? anvil_const_null(cg->anvil_ctx, src)
            : codegen_const_int_for_type(cg, src, 0);
        return anvil_build_cmp_ne(cg->anvil_ctx, val, zero, cast_name);
    }

    /* A structure or union becomes only a compatible one, qualified or
     * not: its value (its address) is the same. */
    if (mcc_type_is_record(from) && mcc_type_is_record(to) && mcc_type_is_compatible(from, to))
        return val;

    if (mcc_type_is_same(from, to)) {
        /* Validate scalar IR shape even when sema says the C types match;
         * aggregate values are already represented according to their
         * nominal C type and require no conversion. */
        if (mcc_type_is_integer(to)) {
            if (anvil_type_is_integer(src) &&
                anvil_type_bit_width(src) == anvil_type_bit_width(dst) &&
                anvil_type_is_signed(src) == anvil_type_is_signed(dst)) {
                return val;
            }
        } else if (mcc_type_is_floating(to)) {
            if (anvil_type_is_floating(src) &&
                anvil_type_size(src) == anvil_type_size(dst)) return val;
        } else if (mcc_type_is_pointer(to)) {
            /* Compatible C pointer types may still lower to different
             * pointees, e.g. long (*)[2] passed for long (*)[n]. */
            if (anvil_type_is_pointer(src))
                return src == dst ? val
                    : anvil_build_bitcast(cg->anvil_ctx, val, dst, cast_name);
        } else if (mcc_type_is_record(to) || to->kind == TYPE_ARRAY ||
                   to->kind == TYPE_FUNCTION || to->kind == TYPE_VOID) {
            return val;
        }
        mcc_error(cg->mcc_ctx,
                  "IR value type does not match resolved C type '%s'",
                  mcc_type_kind_name(to->kind));
        return NULL;
    }

    if (mcc_type_is_integer(from) && mcc_type_is_integer(to)) {
        unsigned src_bits = anvil_type_bit_width(src);
        unsigned dst_bits = anvil_type_bit_width(dst);
        if (src_bits < dst_bits) {
            return anvil_type_is_signed(src)
                ? anvil_build_sext(cg->anvil_ctx, val, dst, cast_name)
                : anvil_build_zext(cg->anvil_ctx, val, dst, cast_name);
        }
        if (src_bits > dst_bits) {
            return anvil_build_trunc(cg->anvil_ctx, val, dst, cast_name);
        }
        if (anvil_type_is_signed(src) == anvil_type_is_signed(dst)) {
            return val;
        }
        return anvil_build_bitcast(cg->anvil_ctx, val, dst, cast_name);
    }

    if (mcc_type_is_floating(from) && mcc_type_is_floating(to)) {
        if (from->size < to->size) {
            return anvil_build_fpext(cg->anvil_ctx, val, dst, cast_name);
        }
        if (from->size > to->size) {
            return anvil_build_fptrunc(cg->anvil_ctx, val, dst, cast_name);
        }
        return val;
    }

    if (mcc_type_is_integer(from) && mcc_type_is_floating(to)) {
        return anvil_type_is_signed(src)
            ? anvil_build_sitofp(cg->anvil_ctx, val, dst, cast_name)
            : anvil_build_uitofp(cg->anvil_ctx, val, dst, cast_name);
    }

    if (mcc_type_is_floating(from) && mcc_type_is_integer(to)) {
        return to->is_unsigned
            ? anvil_build_fptoui(cg->anvil_ctx, val, dst, cast_name)
            : anvil_build_fptosi(cg->anvil_ctx, val, dst, cast_name);
    }

    if (mcc_type_is_pointer(from) && mcc_type_is_pointer(to)) {
        return anvil_build_bitcast(cg->anvil_ctx, val, dst, cast_name);
    }

    if (mcc_type_is_pointer(from) && mcc_type_is_integer(to)) {
        return anvil_build_ptrtoint(cg->anvil_ctx, val, dst, cast_name);
    }

    if (mcc_type_is_integer(from) && mcc_type_is_pointer(to)) {
        return anvil_build_inttoptr(cg->anvil_ctx, val, dst, cast_name);
    }

    mcc_error(cg->mcc_ctx,
              "unsupported code generation conversion from '%s' to '%s'",
              mcc_type_kind_name(from->kind), mcc_type_kind_name(to->kind));
    return NULL;
}

/* `value`, an integer add, sub, mul or negation computed in `type`, marked no-wrap
 * when C makes its overflow undefined: a signed type of int's rank or
 * above (narrower operands are promoted first, so a narrower type here is
 * an increment of a char or short object, which wraps on conversion), and
 * no -fwrapv. */
static anvil_value_t *codegen_signed_arith(mcc_codegen_t *cg, anvil_value_t *value, mcc_type_t *type)
{
    if (value && type && !cg->mcc_ctx->options.wrapv && type->kind != TYPE_BOOL && mcc_type_is_integer(type) && !type->is_unsigned &&
        mcc_type_sizeof(type) >= mcc_type_sizeof(mcc_type_int(cg->types)))
        anvil_set_no_wrap(value, true);
    return value;
}

static anvil_value_t *codegen_fold_integer_binary(mcc_codegen_t *cg,
                                                  mcc_binop_t op,
                                                  anvil_value_t *lhs,
                                                  anvil_value_t *rhs,
                                                  mcc_type_t *result_type)
{
    if (!anvil_value_is_const_int(lhs) || !anvil_value_is_const_int(rhs)) {
        return NULL;
    }
    if (!result_type || !mcc_type_is_integer(result_type)) return NULL;

    anvil_type_t *operand_type = anvil_value_get_type(lhs);
    unsigned bits = anvil_type_bit_width(operand_type);
    if (bits == 0 || bits > 64) return NULL;
    bool is_unsigned = !anvil_type_is_signed(operand_type);
    uint64_t mask = bits == 64 ? UINT64_MAX
                               : (UINT64_C(1) << bits) - 1;
    uint64_t lu = anvil_const_int_unsigned_value(lhs) & mask;
    uint64_t ru = anvil_const_int_unsigned_value(rhs) & mask;
    int64_t ls, rs;

#define SIGN_EXTEND(raw_, out_) do {                                      \
        uint64_t raw_value_ = (raw_) & mask;                              \
        uint64_t sign_ = UINT64_C(1) << (bits - 1);                       \
        if (!(raw_value_ & sign_)) (out_) = (int64_t)raw_value_;          \
        else if (bits == 64 && raw_value_ == sign_) (out_) = INT64_MIN;   \
        else (out_) = -(int64_t)(((~raw_value_) & mask) + 1);             \
    } while (0)
    SIGN_EXTEND(lu, ls);
    SIGN_EXTEND(ru, rs);
#undef SIGN_EXTEND

    int64_t signed_min = bits == 64 ? INT64_MIN
        : -(INT64_C(1) << (bits - 1));
    int64_t signed_max = bits == 64 ? INT64_MAX
        : (INT64_C(1) << (bits - 1)) - 1;
    uint64_t raw_result = 0;
    bool comparison = false;
    bool bool_result = false;

    switch (op) {
        case BINOP_ADD:
        case BINOP_SUB:
        case BINOP_MUL:
            if (is_unsigned) {
                if (op == BINOP_ADD) raw_result = (lu + ru) & mask;
                else if (op == BINOP_SUB) raw_result = (lu - ru) & mask;
                else raw_result = (lu * ru) & mask;
            } else {
                __int128 wide = op == BINOP_ADD ? (__int128)ls + rs
                    : op == BINOP_SUB ? (__int128)ls - rs
                    : (__int128)ls * rs;
                if (wide < signed_min || wide > signed_max) return NULL;
                raw_result = (uint64_t)(int64_t)wide & mask;
            }
            break;
        case BINOP_DIV:
        case BINOP_MOD:
            if (is_unsigned) {
                if (ru == 0) return NULL;
                raw_result = op == BINOP_DIV ? lu / ru : lu % ru;
            } else {
                if (rs == 0 || (ls == signed_min && rs == -1)) return NULL;
                int64_t value = op == BINOP_DIV ? ls / rs : ls % rs;
                raw_result = (uint64_t)value & mask;
            }
            break;
        case BINOP_BIT_AND: raw_result = lu & ru; break;
        case BINOP_BIT_OR: raw_result = lu | ru; break;
        case BINOP_BIT_XOR: raw_result = lu ^ ru; break;
        case BINOP_LSHIFT:
            if (ru >= bits) return NULL;
            if (is_unsigned) raw_result = (lu << (unsigned)ru) & mask;
            else {
                if (ls < 0) return NULL;
                __int128 wide = (__int128)ls << (unsigned)ru;
                if (wide > signed_max) return NULL;
                raw_result = (uint64_t)(int64_t)wide & mask;
            }
            break;
        case BINOP_RSHIFT:
            if (ru >= bits) return NULL;
            if (is_unsigned || ls >= 0) raw_result = lu >> (unsigned)ru;
            else {
                raw_result = lu >> (unsigned)ru;
                if (ru != 0) raw_result |= mask ^ (mask >> (unsigned)ru);
                raw_result &= mask;
            }
            break;
        case BINOP_EQ: comparison = true; bool_result = lu == ru; break;
        case BINOP_NE: comparison = true; bool_result = lu != ru; break;
        case BINOP_LT: comparison = true; bool_result = is_unsigned ? lu < ru : ls < rs; break;
        case BINOP_GT: comparison = true; bool_result = is_unsigned ? lu > ru : ls > rs; break;
        case BINOP_LE: comparison = true; bool_result = is_unsigned ? lu <= ru : ls <= rs; break;
        case BINOP_GE: comparison = true; bool_result = is_unsigned ? lu >= ru : ls >= rs; break;
        default: return NULL;
    }

    if (comparison) {
        return codegen_const_int_for_mcc_type(cg, result_type,
                                              bool_result ? 1 : 0);
    }
    if (is_unsigned) {
        switch (bits) {
            case 8: return anvil_const_u8(cg->anvil_ctx, (uint8_t)raw_result);
            case 16: return anvil_const_u16(cg->anvil_ctx, (uint16_t)raw_result);
            case 32: return anvil_const_u32(cg->anvil_ctx, (uint32_t)raw_result);
            case 64: return anvil_const_u64(cg->anvil_ctx, raw_result);
            default: return NULL;
        }
    }

    int64_t signed_result;
    uint64_t sign = UINT64_C(1) << (bits - 1);
    if (!(raw_result & sign)) signed_result = (int64_t)raw_result;
    else if (bits == 64 && raw_result == sign) signed_result = INT64_MIN;
    else signed_result = -(int64_t)(((~raw_result) & mask) + 1);
    return codegen_const_int_for_mcc_type(cg, result_type, signed_result);
}

/* C comparison semantics map directly to first-class ANVIL FCMP predicates.
 * In particular != is unordered-or-not-equal while all relational predicates
 * are ordered. The target backend owns IEEE/HFP representation details. */
static anvil_value_t *codegen_float_predicate(mcc_codegen_t *cg,
                                              mcc_binop_t op,
                                              anvil_value_t *lhs,
                                              anvil_value_t *rhs)
{
    anvil_fcmp_pred_t predicate;
    switch (op) {
        case BINOP_EQ: predicate = ANVIL_FCMP_OEQ; break;
        case BINOP_NE: predicate = ANVIL_FCMP_UNE; break;
        case BINOP_LT: predicate = ANVIL_FCMP_OLT; break;
        case BINOP_LE: predicate = ANVIL_FCMP_OLE; break;
        case BINOP_GT: predicate = ANVIL_FCMP_OGT; break;
        case BINOP_GE: predicate = ANVIL_FCMP_OGE; break;
        default: return NULL;
    }
    return anvil_build_fcmp(cg->anvil_ctx, predicate, lhs, rhs, "fcmp");
}

static anvil_value_t *codegen_float_negate(mcc_codegen_t *cg,
                                           anvil_value_t *value)
{
    return anvil_build_fneg(cg->anvil_ctx, value, "fneg");
}

/* Generate code for expression (returns value) */
/* The cursor ANVIL's va_list contract names (an i8*); C's va_list is a
 * char *, whose bytes may be u8. */
static anvil_type_t *va_cursor_type(mcc_codegen_t *cg)
{
    return anvil_type_ptr(cg->anvil_ctx, anvil_type_i8(cg->anvil_ctx));
}

static anvil_value_t *codegen_expr_node(mcc_codegen_t *cg, mcc_ast_node_t *expr);

/* The operand of unary -, + or ~, promoted to the expression's type (C11
 * 6.5.3.3): -c of an unsigned char c is an int. */
static anvil_value_t *codegen_promoted_operand(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    mcc_ast_node_t *operand = expr->data.unary_expr.operand;
    anvil_value_t *value = codegen_expr(cg, operand);
    return value ? codegen_convert_value(cg, value, operand->type, expr->type, "promote") : NULL;
}

/* An expression's instructions take its location; what its parent builds
 * after it takes the parent's again. */
anvil_value_t *codegen_expr(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    if (!expr || !cg->mcc_ctx->options.debug_info)
        return codegen_expr_node(cg, expr);
    anvil_debug_loc_t outer = anvil_get_debug_loc(cg->anvil_ctx);
    codegen_debug_loc(cg, expr->location);
    anvil_value_t *value = codegen_expr_node(cg, expr);
    anvil_set_debug_loc(cg->anvil_ctx, outer.file, outer.line, outer.column);
    return value;
}

static anvil_value_t *codegen_expr_node(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    if (!expr) return NULL;
    
    switch (expr->kind) {
        case AST_INT_LIT: {
            if (expr->type && mcc_type_is_integer(expr->type)) {
                return codegen_const_int_for_mcc_type(cg, expr->type,
                    (int64_t)expr->data.int_lit.value);
            }
            /* Use appropriate type based on suffix */
            switch (expr->data.int_lit.suffix) {
                case INT_SUFFIX_LL:
                case INT_SUFFIX_ULL:
                    return anvil_const_i64(cg->anvil_ctx, (int64_t)expr->data.int_lit.value);
                case INT_SUFFIX_L:
                case INT_SUFFIX_UL:
                    /* On 64-bit systems, long is 64-bit */
                    return anvil_const_i64(cg->anvil_ctx, (int64_t)expr->data.int_lit.value);
                default:
                    return anvil_const_i32(cg->anvil_ctx, (int32_t)expr->data.int_lit.value);
            }
        }
            
        case AST_FLOAT_LIT: {
            double value = codegen_float_literal(cg, expr);
            bool single = expr->data.float_lit.suffix == FLOAT_SUFFIX_F;
            return anvil_const_float_rounded(cg->anvil_ctx, single ? anvil_type_f32(cg->anvil_ctx) : anvil_type_f64(cg->anvil_ctx), value);
        }
            
        case AST_CHAR_LIT:
            return anvil_const_i32(cg->anvil_ctx, (int32_t)expr->data.char_lit.value);
            
        case AST_STRING_LIT:
            return codegen_get_string_literal(cg, expr->data.string_lit.value);

        case AST_NULL_PTR:
            return anvil_const_null(cg->anvil_ctx, codegen_type(cg, expr->type));
            
        case AST_IDENT_EXPR: {
            mcc_symbol_t *sym = expr->data.ident_expr.symbol;
            const char *name = expr->data.ident_expr.name;
            
            /* C99: __func__ predefined identifier */
            if (expr->data.ident_expr.is_func_name) {
                /* Get current function name as string literal */
                const char *func_name = cg->current_func_name ? cg->current_func_name : "";
                size_t length;
                func_name = mcc_charset_convert(cg->mcc_ctx, mcc_exec_charset(cg->mcc_ctx), func_name, strlen(func_name), NULL, &length, expr->location);
                return codegen_get_string_literal(cg, func_name);
            }
            
            anvil_value_t *ptr = codegen_find_local_object(cg, sym, name);
            
            if (ptr) {
                /* For arrays, the pointer IS the value (array decays to pointer) */
                if (sym && sym->type && sym->type->kind == TYPE_ARRAY) {
                    if (mcc_type_has_vla(sym->type))
                        return codegen_vla_decay(cg, sym->type, ptr);

                    anvil_value_t *indices[] = {
                        anvil_const_i64(cg->anvil_ctx, 0),
                        anvil_const_i64(cg->anvil_ctx, 0)
                    };
                    anvil_type_t *array_type = codegen_type(cg, sym->type);
                    return anvil_build_gep(cg->anvil_ctx, array_type, ptr,
                                           indices, 2, "array.decay");
                }
                /* Load from local variable */
                mcc_type_t *type = sym ? sym->type : mcc_type_int(cg->types);
                return codegen_load_lvalue(cg, expr, type, ptr, "load");
            }
            
            if (sym && sym->kind == SYM_FUNC)
                return codegen_function_designator(cg, expr);
            
            /* Global variable - create global reference and load */
            if (sym && sym->kind == SYM_VAR) {
                anvil_value_t *global = codegen_global_address(cg, sym, name, false);
                return global ? codegen_load_lvalue(cg, expr, codegen_object_type(cg, sym), global, "gload") : NULL;
            }
            
            /* Enum constant - return its integer value */
            if (sym && sym->kind == SYM_ENUM_CONST) {
                return anvil_const_i32(cg->anvil_ctx, sym->data.enum_value);
            }
            
            return NULL;
        }
        
        case AST_BINARY_EXPR: {
            mcc_binop_t op = expr->data.binary_expr.op;
            
            /* Handle assignment */
            if (op >= BINOP_ASSIGN && op <= BINOP_RSHIFT_ASSIGN) {
                int errors = mcc_reported_error_count(cg->mcc_ctx);
                codegen_place_t lhs_place;
                bool lhs_ok = codegen_place(cg, expr->data.binary_expr.lhs, &lhs_place);
                anvil_value_t *rhs = codegen_expr(cg, expr->data.binary_expr.rhs);
                if (!lhs_ok || !rhs)
                    return codegen_report_unimplemented(cg, errors, expr, "assignment");

                mcc_type_t *lhs_c_type = expr->data.binary_expr.lhs->type;
                mcc_type_t *rhs_c_type = expr->data.binary_expr.rhs->type;
                anvil_value_t *result;

                if (op == BINOP_ASSIGN) {
                    result = codegen_convert_value(cg, rhs, rhs_c_type,
                                                   lhs_c_type, "assign.cast");
                } else if ((op == BINOP_ADD_ASSIGN || op == BINOP_SUB_ASSIGN) &&
                           mcc_type_is_pointer(mcc_type_through_typedefs(lhs_c_type))) {
                    /* p += n / p -= n step whole pointee objects. */
                    anvil_value_t *pointer = codegen_place_load(cg, lhs_c_type,
                                                                &lhs_place, "lhs");
                    result = codegen_pointer_offset(cg, mcc_type_through_typedefs(lhs_c_type),
                                                    pointer, rhs,
                                                    op == BINOP_SUB_ASSIGN);
                } else {
                    /* C compound assignments perform the operation after the
                     * usual promotions, then convert once back to the lhs.
                     * Doing the operation in the narrow lhs type is observably
                     * wrong (and made unsigned /= select signed division). */
                    mcc_type_t *op_lhs_type;
                    mcc_type_t *op_rhs_type;
                    if (op == BINOP_LSHIFT_ASSIGN ||
                        op == BINOP_RSHIFT_ASSIGN) {
                        op_lhs_type = mcc_type_promote(cg->types, lhs_c_type);
                        op_rhs_type = mcc_type_promote(cg->types, rhs_c_type);
                    } else {
                        op_lhs_type = mcc_type_common(cg->types, lhs_c_type,
                                                     rhs_c_type);
                        op_rhs_type = op_lhs_type;
                    }

                    anvil_value_t *lhs = codegen_place_load(cg, lhs_c_type, &lhs_place, "lhs");
                    lhs = codegen_convert_value(cg, lhs, lhs_c_type,
                                                op_lhs_type, "lhs.promote");
                    rhs = codegen_convert_value(cg, rhs, rhs_c_type,
                                                op_rhs_type, "rhs.promote");
                    if (!lhs || !rhs) return NULL;

                    bool floating = mcc_type_is_floating(op_lhs_type);

                    switch (op) {
                        case BINOP_ADD_ASSIGN:
                            result = floating ? anvil_build_fadd(cg->anvil_ctx, lhs, rhs, "add") : codegen_signed_arith(cg, anvil_build_add(cg->anvil_ctx, lhs, rhs, "add"), op_lhs_type);
                            break;
                        case BINOP_SUB_ASSIGN:
                            result = floating ? anvil_build_fsub(cg->anvil_ctx, lhs, rhs, "sub") : codegen_signed_arith(cg, anvil_build_sub(cg->anvil_ctx, lhs, rhs, "sub"), op_lhs_type);
                            break;
                        case BINOP_MUL_ASSIGN:
                            result = floating ? anvil_build_fmul(cg->anvil_ctx, lhs, rhs, "mul") : codegen_signed_arith(cg, anvil_build_mul(cg->anvil_ctx, lhs, rhs, "mul"), op_lhs_type);
                            break;
                        case BINOP_DIV_ASSIGN:
                            if (floating)
                            {
                                result = anvil_build_fdiv(cg->anvil_ctx, lhs, rhs, "div");
                                break;
                            }

                            result = op_lhs_type && op_lhs_type->is_unsigned
                                ? anvil_build_udiv(cg->anvil_ctx, lhs, rhs, "div")
                                : anvil_build_sdiv(cg->anvil_ctx, lhs, rhs, "div");
                            break;
                        case BINOP_MOD_ASSIGN:
                            result = op_lhs_type && op_lhs_type->is_unsigned
                                ? anvil_build_umod(cg->anvil_ctx, lhs, rhs, "mod")
                                : anvil_build_smod(cg->anvil_ctx, lhs, rhs, "mod");
                            break;
                        case BINOP_AND_ASSIGN:
                            result = anvil_build_and(cg->anvil_ctx, lhs, rhs, "and");
                            break;
                        case BINOP_OR_ASSIGN:
                            result = anvil_build_or(cg->anvil_ctx, lhs, rhs, "or");
                            break;
                        case BINOP_XOR_ASSIGN:
                            result = anvil_build_xor(cg->anvil_ctx, lhs, rhs, "xor");
                            break;
                        case BINOP_LSHIFT_ASSIGN:
                            result = anvil_build_shl(cg->anvil_ctx, lhs, rhs, "shl");
                            break;
                        case BINOP_RSHIFT_ASSIGN:
                            result = op_lhs_type && op_lhs_type->is_unsigned
                                ? anvil_build_shr(cg->anvil_ctx, lhs, rhs, "shr")
                                : anvil_build_sar(cg->anvil_ctx, lhs, rhs, "sar");
                            break;
                        default:
                            result = NULL;
                            break;
                    }
                    result = codegen_convert_value(cg, result, op_lhs_type,
                                                   lhs_c_type, "assign.cast");
                }

                result = result ? codegen_place_store(cg, lhs_c_type, result, &lhs_place) : NULL;
                if (!result) {
                    mcc_error_at(cg->mcc_ctx, expr->location, "cannot lower assignment to valid IR");
                    return NULL;
                }
                return result;
            }
            
            /* Handle short-circuit logical operators */
            if (op == BINOP_AND || op == BINOP_OR) {
                /* Use a temporary variable instead of PHI (simpler codegen) */
                anvil_type_t *i32_type = anvil_type_i32(cg->anvil_ctx);
                anvil_value_t *result_ptr = codegen_entry_alloca(cg, i32_type, "land.result");
                
                anvil_value_t *lhs = codegen_expr(cg, expr->data.binary_expr.lhs);
                
                int id = cg->label_counter++;
                char rhs_name[32], end_name[32];
                snprintf(rhs_name, sizeof(rhs_name), "land%d.rhs", id);
                snprintf(end_name, sizeof(end_name), "land%d.end", id);
                
                anvil_block_t *rhs_block = anvil_block_create(cg->current_func, rhs_name);
                anvil_block_t *end_block = anvil_block_create(cg->current_func, end_name);
                
                anvil_value_t *zero = anvil_const_i32(cg->anvil_ctx, 0);
                anvil_value_t *one = anvil_const_i32(cg->anvil_ctx, 1);
                anvil_value_t *lhs_bool = codegen_to_bool(cg, lhs);
                
                if (op == BINOP_AND) {
                    /* AND: if LHS is false, result is 0; else evaluate RHS */
                    anvil_build_store(cg->anvil_ctx, zero, result_ptr);
                    anvil_build_br_cond(cg->anvil_ctx, lhs_bool, rhs_block, end_block);
                } else {
                    /* OR: if LHS is true, result is 1; else evaluate RHS */
                    anvil_build_store(cg->anvil_ctx, one, result_ptr);
                    anvil_build_br_cond(cg->anvil_ctx, lhs_bool, end_block, rhs_block);
                }
                codegen_branch_hint(cg, expr->data.binary_expr.lhs);
                
                /* RHS block */
                codegen_set_current_block(cg, rhs_block);
                anvil_value_t *rhs = codegen_expr(cg, expr->data.binary_expr.rhs);
                anvil_value_t *rhs_bool = codegen_to_bool(cg, rhs);
                anvil_value_t *rhs_i32 = codegen_convert_value(cg, rhs_bool,
                    mcc_type_uchar(cg->types), mcc_type_int(cg->types),
                    "bool.cast");
                anvil_build_store(cg->anvil_ctx, rhs_i32, result_ptr);
                anvil_build_br(cg->anvil_ctx, end_block);
                
                /* End block - load result */
                codegen_set_current_block(cg, end_block);
                return anvil_build_load(cg->anvil_ctx, i32_type, result_ptr, "land.val");
            }
            
            /* Regular binary operators */
            anvil_value_t *lhs = codegen_expr(cg, expr->data.binary_expr.lhs);
            anvil_value_t *rhs = codegen_expr(cg, expr->data.binary_expr.rhs);
            
            if (!lhs || !rhs) return NULL;
            
            /* Handle pointer arithmetic.  Array and function operands have
             * already decayed to pointers; their types must decay too. */
            mcc_type_t *lhs_type = expr->data.binary_expr.lhs->type;
            mcc_type_t *rhs_type = expr->data.binary_expr.rhs->type;
            mcc_type_kind_t lhs_kind = lhs_type ? mcc_type_through_typedefs(lhs_type)->kind : TYPE_VOID;
            mcc_type_kind_t rhs_kind = rhs_type ? mcc_type_through_typedefs(rhs_type)->kind : TYPE_VOID;
            if (lhs_kind == TYPE_ARRAY || lhs_kind == TYPE_FUNCTION)
                lhs_type = codegen_decay_type(cg, lhs_type);
            if (rhs_kind == TYPE_ARRAY || rhs_kind == TYPE_FUNCTION)
                rhs_type = codegen_decay_type(cg, rhs_type);
            
            if ((op == BINOP_ADD || op == BINOP_SUB) && lhs_type && lhs_type->kind == TYPE_POINTER) {
                if (op == BINOP_SUB && rhs_type && rhs_type->kind == TYPE_POINTER) {
                    anvil_value_t *diff = codegen_pointer_diff(cg, lhs_type, lhs, rhs);
                    return codegen_convert_value(cg, diff, mcc_type_ptrdiff_t(cg->types),
                                                 expr->type, "ptrdiff.cast");
                }
                return codegen_pointer_offset(cg, lhs_type, lhs, rhs, op == BINOP_SUB);
            }
            
            if (op == BINOP_ADD && rhs_type && rhs_type->kind == TYPE_POINTER)
                return codegen_pointer_offset(cg, rhs_type, rhs, lhs, false);

            if (op >= BINOP_EQ && op <= BINOP_GE) {
                if (mcc_type_is_pointer(lhs_type) && mcc_type_is_integer(rhs_type)) {
                    rhs = codegen_convert_value(cg, rhs, rhs_type, lhs_type,
                                                "null.cast");
                    rhs_type = lhs_type;
                } else if (mcc_type_is_integer(lhs_type) && mcc_type_is_pointer(rhs_type)) {
                    lhs = codegen_convert_value(cg, lhs, lhs_type, rhs_type,
                                                "null.cast");
                    lhs_type = rhs_type;
                } else if (mcc_type_is_pointer(lhs_type) && mcc_type_is_pointer(rhs_type) &&
                           !anvil_types_equal(anvil_value_get_type(lhs), anvil_value_get_type(rhs))) {
                    /* Compatible C types may lower to different ones: int (*)() and int (*)(int). */
                    rhs = codegen_convert_value(cg, rhs, rhs_type, lhs_type,
                                                "ptr.cmp.cast");
                    rhs_type = lhs_type;
                }
            }

            if (mcc_type_is_arithmetic(lhs_type) && mcc_type_is_arithmetic(rhs_type)) {
                mcc_type_t *operand_type = NULL;
                if (op >= BINOP_EQ && op <= BINOP_GE) {
                    operand_type = mcc_type_common(cg->types, lhs_type, rhs_type);
                } else if (op == BINOP_LSHIFT || op == BINOP_RSHIFT) {
                    mcc_type_t *lhs_promoted = mcc_type_promote(cg->types, lhs_type);
                    mcc_type_t *rhs_promoted = mcc_type_promote(cg->types, rhs_type);
                    lhs = codegen_convert_value(cg, lhs, lhs_type, lhs_promoted,
                                                "lhs.promote");
                    rhs = codegen_convert_value(cg, rhs, rhs_type, rhs_promoted,
                                                "rhs.promote");
                    lhs_type = lhs_promoted;
                    rhs_type = rhs_promoted;
                } else {
                    operand_type = expr->type;
                }

                if (operand_type) {
                    lhs = codegen_convert_value(cg, lhs, lhs_type, operand_type,
                                                "lhs.cast");
                    rhs = codegen_convert_value(cg, rhs, rhs_type, operand_type,
                                                "rhs.cast");
                    lhs_type = operand_type;
                    rhs_type = operand_type;
                }
            }

            anvil_value_t *folded =
                codegen_fold_integer_binary(cg, op, lhs, rhs, expr->type);
            if (folded) return folded;
            
            switch (op) {
                case BINOP_ADD:
                    if (expr->type && mcc_type_is_floating(expr->type)) {
                        return anvil_build_fadd(cg->anvil_ctx, lhs, rhs, "fadd");
                    }
                    return codegen_signed_arith(cg, anvil_build_add(cg->anvil_ctx, lhs, rhs, "add"), expr->type);
                case BINOP_SUB:
                    if (expr->type && mcc_type_is_floating(expr->type)) {
                        return anvil_build_fsub(cg->anvil_ctx, lhs, rhs, "fsub");
                    }
                    return codegen_signed_arith(cg, anvil_build_sub(cg->anvil_ctx, lhs, rhs, "sub"), expr->type);
                case BINOP_MUL:
                    if (expr->type && mcc_type_is_floating(expr->type)) {
                        return anvil_build_fmul(cg->anvil_ctx, lhs, rhs, "fmul");
                    }
                    return codegen_signed_arith(cg, anvil_build_mul(cg->anvil_ctx, lhs, rhs, "mul"), expr->type);
                case BINOP_DIV:
                    if (expr->type && mcc_type_is_floating(expr->type)) {
                        return anvil_build_fdiv(cg->anvil_ctx, lhs, rhs, "fdiv");
                    }
                    if (expr->type && expr->type->is_unsigned) {
                        return anvil_build_udiv(cg->anvil_ctx, lhs, rhs, "udiv");
                    }
                    return anvil_build_sdiv(cg->anvil_ctx, lhs, rhs, "sdiv");
                case BINOP_MOD:
                    if (expr->type && expr->type->is_unsigned) {
                        return anvil_build_umod(cg->anvil_ctx, lhs, rhs, "umod");
                    }
                    return anvil_build_smod(cg->anvil_ctx, lhs, rhs, "smod");
                case BINOP_BIT_AND:
                    return anvil_build_and(cg->anvil_ctx, lhs, rhs, "and");
                case BINOP_BIT_OR:
                    return anvil_build_or(cg->anvil_ctx, lhs, rhs, "or");
                case BINOP_BIT_XOR:
                    return anvil_build_xor(cg->anvil_ctx, lhs, rhs, "xor");
                case BINOP_LSHIFT:
                    return anvil_build_shl(cg->anvil_ctx, lhs, rhs, "shl");
                case BINOP_RSHIFT:
                    if (expr->data.binary_expr.lhs->type &&
                        expr->data.binary_expr.lhs->type->is_unsigned) {
                        return anvil_build_shr(cg->anvil_ctx, lhs, rhs, "shr");
                    }
                    return anvil_build_sar(cg->anvil_ctx, lhs, rhs, "sar");
                case BINOP_EQ:
                    if (lhs_type && mcc_type_is_floating(lhs_type)) {
                        return codegen_convert_value(cg,
                            codegen_float_predicate(cg, op, lhs, rhs),
                            mcc_type_uchar(cg->types), expr->type, "fcmp.cast");
                    }
                    return codegen_convert_value(cg,
                        anvil_build_cmp_eq(cg->anvil_ctx, lhs, rhs, "eq"),
                        mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                case BINOP_NE:
                    if (lhs_type && mcc_type_is_floating(lhs_type)) {
                        return codegen_convert_value(cg,
                            codegen_float_predicate(cg, op, lhs, rhs),
                            mcc_type_uchar(cg->types), expr->type, "fcmp.cast");
                    }
                    return codegen_convert_value(cg,
                        anvil_build_cmp_ne(cg->anvil_ctx, lhs, rhs, "ne"),
                        mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                case BINOP_LT:
                    if (lhs_type && mcc_type_is_floating(lhs_type)) {
                        return codegen_convert_value(cg,
                            codegen_float_predicate(cg, op, lhs, rhs),
                            mcc_type_uchar(cg->types), expr->type, "fcmp.cast");
                    }
                    if (mcc_type_is_pointer(lhs_type)) {
                        anvil_type_t *uintptr_type = codegen_uintptr_type(cg);
                        lhs = anvil_build_ptrtoint(cg->anvil_ctx, lhs,
                                                  uintptr_type, "ptr.lhs");
                        rhs = anvil_build_ptrtoint(cg->anvil_ctx, rhs,
                                                  uintptr_type, "ptr.rhs");
                        return codegen_convert_value(cg,
                            anvil_build_cmp_ult(cg->anvil_ctx, lhs, rhs, "ptr.ult"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    if (lhs_type && lhs_type->is_unsigned) {
                        return codegen_convert_value(cg,
                            anvil_build_cmp_ult(cg->anvil_ctx, lhs, rhs, "ult"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    return codegen_convert_value(cg,
                        anvil_build_cmp_lt(cg->anvil_ctx, lhs, rhs, "lt"),
                        mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                case BINOP_GT:
                    if (lhs_type && mcc_type_is_floating(lhs_type)) {
                        return codegen_convert_value(cg,
                            codegen_float_predicate(cg, op, lhs, rhs),
                            mcc_type_uchar(cg->types), expr->type, "fcmp.cast");
                    }
                    if (mcc_type_is_pointer(lhs_type)) {
                        anvil_type_t *uintptr_type = codegen_uintptr_type(cg);
                        lhs = anvil_build_ptrtoint(cg->anvil_ctx, lhs,
                                                  uintptr_type, "ptr.lhs");
                        rhs = anvil_build_ptrtoint(cg->anvil_ctx, rhs,
                                                  uintptr_type, "ptr.rhs");
                        return codegen_convert_value(cg,
                            anvil_build_cmp_ugt(cg->anvil_ctx, lhs, rhs, "ptr.ugt"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    if (lhs_type && lhs_type->is_unsigned) {
                        return codegen_convert_value(cg,
                            anvil_build_cmp_ugt(cg->anvil_ctx, lhs, rhs, "ugt"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    return codegen_convert_value(cg,
                        anvil_build_cmp_gt(cg->anvil_ctx, lhs, rhs, "gt"),
                        mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                case BINOP_LE:
                    if (lhs_type && mcc_type_is_floating(lhs_type)) {
                        return codegen_convert_value(cg,
                            codegen_float_predicate(cg, op, lhs, rhs),
                            mcc_type_uchar(cg->types), expr->type, "fcmp.cast");
                    }
                    if (mcc_type_is_pointer(lhs_type)) {
                        anvil_type_t *uintptr_type = codegen_uintptr_type(cg);
                        lhs = anvil_build_ptrtoint(cg->anvil_ctx, lhs,
                                                  uintptr_type, "ptr.lhs");
                        rhs = anvil_build_ptrtoint(cg->anvil_ctx, rhs,
                                                  uintptr_type, "ptr.rhs");
                        return codegen_convert_value(cg,
                            anvil_build_cmp_ule(cg->anvil_ctx, lhs, rhs, "ptr.ule"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    if (lhs_type && lhs_type->is_unsigned) {
                        return codegen_convert_value(cg,
                            anvil_build_cmp_ule(cg->anvil_ctx, lhs, rhs, "ule"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    return codegen_convert_value(cg,
                        anvil_build_cmp_le(cg->anvil_ctx, lhs, rhs, "le"),
                        mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                case BINOP_GE:
                    if (lhs_type && mcc_type_is_floating(lhs_type)) {
                        return codegen_convert_value(cg,
                            codegen_float_predicate(cg, op, lhs, rhs),
                            mcc_type_uchar(cg->types), expr->type, "fcmp.cast");
                    }
                    if (mcc_type_is_pointer(lhs_type)) {
                        anvil_type_t *uintptr_type = codegen_uintptr_type(cg);
                        lhs = anvil_build_ptrtoint(cg->anvil_ctx, lhs,
                                                  uintptr_type, "ptr.lhs");
                        rhs = anvil_build_ptrtoint(cg->anvil_ctx, rhs,
                                                  uintptr_type, "ptr.rhs");
                        return codegen_convert_value(cg,
                            anvil_build_cmp_uge(cg->anvil_ctx, lhs, rhs, "ptr.uge"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    if (lhs_type && lhs_type->is_unsigned) {
                        return codegen_convert_value(cg,
                            anvil_build_cmp_uge(cg->anvil_ctx, lhs, rhs, "uge"),
                            mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                    }
                    return codegen_convert_value(cg,
                        anvil_build_cmp_ge(cg->anvil_ctx, lhs, rhs, "ge"),
                        mcc_type_uchar(cg->types), expr->type, "cmp.cast");
                default:
                    return NULL;
            }
        }
        
        case AST_UNARY_EXPR: {
            mcc_unop_t op = expr->data.unary_expr.op;
            
            switch (op) {
                case UNOP_NEG: {
                    anvil_value_t *val = codegen_promoted_operand(cg, expr);
                    if (expr->type && mcc_type_is_floating(expr->type)) {
                        return codegen_float_negate(cg, val);
                    }
                    return val ? codegen_signed_arith(cg, anvil_build_neg(cg->anvil_ctx, val, "neg"), expr->type) : NULL;
                }
                case UNOP_POS:
                    return codegen_promoted_operand(cg, expr);
                case UNOP_NOT: {
                    anvil_value_t *val = codegen_expr(cg, expr->data.unary_expr.operand);
                    anvil_value_t *as_bool = codegen_to_bool(cg, val);
                    anvil_value_t *zero = anvil_const_i1(cg->anvil_ctx, false);
                    return codegen_convert_value(cg,
                        anvil_build_cmp_eq(cg->anvil_ctx, as_bool, zero, "not"),
                        mcc_type_uchar(cg->types), expr->type, "not.cast");
                }
                case UNOP_BIT_NOT: {
                    anvil_value_t *val = codegen_promoted_operand(cg, expr);
                    return val ? anvil_build_not(cg->anvil_ctx, val, "bitnot") : NULL;
                }
                case UNOP_DEREF: {
                    anvil_value_t *ptr = codegen_expr(cg, expr->data.unary_expr.operand);
                    /* *p of a function pointer designates the function, whose value is its address. */
                    if (expr->type && mcc_type_through_typedefs(expr->type)->kind == TYPE_FUNCTION)
                        return ptr;
                    return codegen_load_lvalue(cg, expr, expr->type, ptr, "deref");
                }
                case UNOP_ADDR: {
                    mcc_ast_node_t *operand = expr->data.unary_expr.operand;
                    anvil_value_t *address = codegen_lvalue(cg, operand);
                    operand = mcc_ast_designated(operand);
                    return operand && operand->kind == AST_IDENT_EXPR ? codegen_object_address(cg, address) : address;
                }
                case UNOP_PRE_INC:
                case UNOP_PRE_DEC:
                case UNOP_POST_INC:
                case UNOP_POST_DEC: {
                    codegen_place_t place;
                    if (!codegen_place(cg, expr->data.unary_expr.operand, &place))
                        return NULL;
                    mcc_type_t *operand_type = expr->data.unary_expr.operand->type;
                    mcc_type_t *object = mcc_type_through_typedefs(operand_type);
                    bool decrement = op == UNOP_PRE_DEC || op == UNOP_POST_DEC;
                    anvil_value_t *val = codegen_place_load(cg, operand_type, &place, "val");
                    anvil_value_t *result;
                    if (!val) {
                        return NULL;
                    } else if (object && object->kind == TYPE_POINTER) {
                        result = codegen_pointer_offset(cg, object, val, anvil_const_i64(cg->anvil_ctx, 1), decrement);
                    } else if (object && object->kind == TYPE_BOOL) {
                        /* b + 1 and b - 1 converted back to _Bool: true, and !b. */
                        result = decrement ? anvil_build_xor(cg->anvil_ctx, val, anvil_const_i1(cg->anvil_ctx, true), "dec")
                                           : anvil_const_i1(cg->anvil_ctx, true);
                    } else {
                        anvil_value_t *one = codegen_const_int_for_mcc_type(cg, operand_type, 1);
                        result = codegen_signed_arith(cg, decrement ? anvil_build_sub(cg->anvil_ctx, val, one, "dec")
                                                                    : anvil_build_add(cg->anvil_ctx, val, one, "inc"), operand_type);
                    }
                    result = result ? codegen_place_store(cg, operand_type, result, &place) : NULL;
                    return op == UNOP_PRE_INC || op == UNOP_PRE_DEC || !result ? result : val;
                }
                default:
                    return NULL;
            }
        }
        
        case AST_TERNARY_EXPR: {
            /* Use a temporary variable instead of PHI (simpler codegen);
             * both arms void (C11 6.5.15p3): only their effects. */
            bool is_void = mcc_type_is_void(expr->type);
            anvil_type_t *type = is_void ? NULL : codegen_type(cg, expr->type);
            if (!is_void && !type) return NULL;
            anvil_value_t *result_ptr = is_void ? NULL : codegen_entry_alloca(cg, type, "ternary.result");
            
            anvil_value_t *cond = codegen_expr(cg, expr->data.ternary_expr.cond);
            
            int id = cg->label_counter++;
            char then_name[32], else_name[32], end_name[32];
            snprintf(then_name, sizeof(then_name), "ternary%d.then", id);
            snprintf(else_name, sizeof(else_name), "ternary%d.else", id);
            snprintf(end_name, sizeof(end_name), "ternary%d.end", id);
            
            anvil_block_t *then_block = anvil_block_create(cg->current_func, then_name);
            anvil_block_t *else_block = anvil_block_create(cg->current_func, else_name);
            anvil_block_t *end_block = anvil_block_create(cg->current_func, end_name);
            
            anvil_value_t *cond_bool = codegen_to_bool(cg, cond);
            anvil_build_br_cond(cg->anvil_ctx, cond_bool, then_block, else_block);
            codegen_branch_hint(cg, expr->data.ternary_expr.cond);
            
            /* Then block */
            codegen_set_current_block(cg, then_block);
            anvil_value_t *then_val = codegen_expr(cg, expr->data.ternary_expr.then_expr);
            if (!is_void) {
                then_val = codegen_convert_value(cg, then_val, expr->data.ternary_expr.then_expr->type, expr->type, "ternary.cast");
                codegen_store_object(cg, expr->type, then_val, result_ptr);
            }
            anvil_build_br(cg->anvil_ctx, end_block);
            
            /* Else block */
            codegen_set_current_block(cg, else_block);
            anvil_value_t *else_val = codegen_expr(cg, expr->data.ternary_expr.else_expr);
            if (!is_void) {
                else_val = codegen_convert_value(cg, else_val, expr->data.ternary_expr.else_expr->type, expr->type, "ternary.cast");
                codegen_store_object(cg, expr->type, else_val, result_ptr);
            }
            anvil_build_br(cg->anvil_ctx, end_block);
            
            /* End block - load result */
            codegen_set_current_block(cg, end_block);
            return is_void ? NULL : codegen_load_object(cg, expr->type, result_ptr, "ternary.val");
        }
        
        case AST_CALL_EXPR: {
            mcc_ast_node_t *callee_node = expr->data.call_expr.func;
            if (callee_node && callee_node->kind == AST_IDENT_EXPR)
            {
                const char *callee_name = callee_node->data.ident_expr.name;
                if (strcmp(callee_name, "__anvil_va_start_into") == 0 || strcmp(callee_name, "__anvil_va_copy_into") == 0)
                {
                    bool start = strcmp(callee_name, "__anvil_va_start_into") == 0;
                    if (expr->data.call_expr.num_args != (start ? 1u : 2u))
                    {
                        mcc_error_at(cg->mcc_ctx, expr->location, "native va_list operation has the wrong number of operands");
                        return NULL;
                    }

                    anvil_type_t *pointer = va_cursor_type(cg);
                    anvil_value_t *destination = codegen_expr(cg, expr->data.call_expr.args[0]);
                    anvil_value_t *source = start ? anvil_build_va_start(cg->anvil_ctx, "va.start") : codegen_expr(cg, expr->data.call_expr.args[1]);
                    if (source)
                        source = anvil_build_bitcast(cg->anvil_ctx, source, pointer, "va.native.cursor");

                    if (!anvil_build_va_copy_into(cg->anvil_ctx, destination, source))
                    {
                        mcc_error_at(cg->mcc_ctx, expr->location, "target cannot initialize native va_list: %s", anvil_ctx_get_error(cg->anvil_ctx));
                        return NULL;
                    }

                    return anvil_build_bitcast(cg->anvil_ctx, destination, pointer, "va.native.destination");
                }

                if (strcmp(callee_name, "__anvil_va_start") == 0)
                {
                    anvil_value_t *cursor = anvil_build_va_start(cg->anvil_ctx, "va.start");
                    if (!cursor) {
                        mcc_error_at(cg->mcc_ctx, expr->location, "va_start requires a variadic function");
                        return NULL;
                    }

                    return anvil_build_bitcast(cg->anvil_ctx, cursor, codegen_type(cg, expr->type), "va.list");
                }

                if (strcmp(callee_name, "__anvil_va_copy") == 0)
                {
                    anvil_type_t *cursor_type = va_cursor_type(cg);
                    anvil_value_t *source = expr->data.call_expr.num_args == 1 ? codegen_expr(cg, expr->data.call_expr.args[0]) : NULL;
                    if (source)
                        source = anvil_build_bitcast(cg->anvil_ctx, source, cursor_type, "va.cursor");
                    anvil_value_t *copy = anvil_build_va_copy(cg->anvil_ctx, source, "va.copy");
                    if (!copy) {
                        mcc_error_at(cg->mcc_ctx, expr->location, "target cannot lower va_copy: %s", anvil_ctx_get_error(cg->anvil_ctx));
                        return NULL;
                    }

                    return anvil_build_bitcast(cg->anvil_ctx, copy, codegen_type(cg, expr->type), "va.list");
                }

                if (strcmp(callee_name, "__anvil_va_arg") == 0 || strcmp(callee_name, "__anvil_va_arg_at") == 0)
                {
                    mcc_ast_node_t *size_node = expr->data.call_expr.num_args == 2 ? expr->data.call_expr.args[1] : NULL;
                    if (!size_node || size_node->kind != AST_SIZEOF_EXPR || !size_node->data.sizeof_expr.type_arg)
                    {
                        mcc_error_at(cg->mcc_ctx, expr->location, "va_arg requires a type operand");
                        return NULL;
                    }

                    anvil_value_t *storage = codegen_expr(cg, expr->data.call_expr.args[0]);
                    anvil_type_t *cursor_type = va_cursor_type(cg);
                    if (strcmp(callee_name, "__anvil_va_arg_at") == 0)
                    {
                        anvil_value_t *cursor = anvil_build_bitcast(cg->anvil_ctx, storage, cursor_type, "va.native.cursor");
                        storage = codegen_entry_alloca(cg, cursor_type, "va.cursor.reference");
                        if (!anvil_build_store(cg->anvil_ctx, cursor, storage))
                            return NULL;
                    }
                    else if (storage)
                    {
                        storage = anvil_build_bitcast(cg->anvil_ctx, storage, anvil_type_ptr(cg->anvil_ctx, cursor_type), "va.cursor.storage");
                    }

                    anvil_type_t *object = codegen_type(cg, size_node->data.sizeof_expr.type_arg);
                    anvil_value_t *pointer = anvil_build_va_arg(cg->anvil_ctx, storage, object, "va.argument");
                    if (!pointer)
                    {
                        mcc_error_at(cg->mcc_ctx, expr->location, "target cannot lower va_arg for this type: %s", anvil_ctx_get_error(cg->anvil_ctx));
                        return NULL;
                    }

                    return anvil_build_bitcast(cg->anvil_ctx, pointer, codegen_type(cg, expr->type), "va.address");
                }
            }

            anvil_value_t *routine_result;
            if (codegen_math_routine(cg, expr, &routine_result) || codegen_builtin(cg, expr, &routine_result) ||
                codegen_memory_routine(cg, expr, &routine_result))
                return routine_result;

            mcc_type_t *callee_type = codegen_callee_function_type(callee_node);
            bool unprototyped = callee_type && callee_type->data.function.is_oldstyle;
            if (unprototyped)
                callee_type = codegen_unprototyped_call_type(cg, expr, callee_type);
            anvil_type_t *call_type = callee_type ? codegen_type(cg, callee_type) : NULL;
            anvil_value_t *func = call_type ? codegen_callee(cg, callee_node, call_type, unprototyped) : NULL;
            if (!func)
                return NULL;
            anvil_abi_value_plan_t result_plan;
            if (!callee_type || !codegen_abi_plan(cg, callee_type->data.function.return_type, true, &result_plan))
                return NULL;

            size_t hidden = result_plan.kind == ANVIL_ABI_VALUE_INDIRECT ? 1 : 0;
            anvil_value_t *result_pointer = NULL;
            
            size_t num_args = expr->data.call_expr.num_args;
            anvil_value_t **args = NULL;
            anvil_param_attr_t *attrs = NULL;
            mcc_func_param_t *param = callee_type ? callee_type->data.function.params : NULL;
            if (num_args + hidden > 0) {
                if (num_args >= SIZE_MAX / sizeof(anvil_value_t *)) {
                    mcc_error(cg->mcc_ctx, "call argument table overflow");
                    return NULL;
                }
                args = mcc_alloc_array(cg->mcc_ctx, num_args + hidden, sizeof(*args));
                attrs = mcc_alloc_array(cg->mcc_ctx, num_args + hidden, sizeof(*attrs));
                if (!args || !attrs)
                    return NULL;
                for (size_t k = 0; k < num_args + hidden; k++)
                    attrs[k] = ANVIL_PARAM_PLAIN;

                if (hidden)
                {
                    result_pointer = codegen_abi_temporary(cg, callee_type->data.function.return_type, result_plan.temporary_alignment);
                    args[0] = result_pointer;
                }
                for (size_t i = 0; i < num_args; i++) {
                    mcc_ast_node_t *arg_node = expr->data.call_expr.args[i];
                    mcc_type_t *target_type = NULL;
                    bool unnamed = !param;
                    if (param) {
                        target_type = param->type;
                        param = param->next;
                    } else {
                        target_type = codegen_default_arg_type(cg, arg_node->type);
                    }
                    if (codegen_type_is_record(target_type)) {
                        anvil_abi_value_plan_t plan;
                        if (!codegen_abi_plan(cg, target_type, false, &plan))
                            return NULL;

                        anvil_value_t *object = codegen_expr(cg, arg_node);
                        args[i + hidden] = codegen_abi_pack(cg, target_type, object, &plan);
                        /* An unnamed record is passed by value as the target's
                         * variadic convention says. */
                        if (unnamed && codegen_abi_uses_param_attrs(cg))
                            attrs[i + hidden] = ANVIL_PARAM_BYVAL;
                    } else {
                        args[i + hidden] = codegen_expr(cg, arg_node);
                        args[i + hidden] = codegen_convert_value(cg, args[i + hidden], arg_node->type,
                                                        target_type, "arg.cast");
                    }
                }
            }
            
            anvil_value_t *result = NULL;
            if (!anvil_build_call_attrs(cg->anvil_ctx, func, args, attrs,
                                        num_args + hidden, "call", &result)) {
                return NULL;
            }
            if (codegen_call_returns_twice(callee_node))
                anvil_func_set_tail_calls(cg->current_func, false);
            if (hidden)
                return result_pointer;

            if (codegen_type_is_record(expr->type))
            {
                result_pointer = codegen_abi_temporary(cg, expr->type, result_plan.temporary_alignment);
                if (!codegen_abi_unpack(cg, expr->type, result, result_pointer, &result_plan))
                    return NULL;

                return result_pointer;
            }
            return result;
        }
        
        case AST_SUBSCRIPT_EXPR: {
            anvil_value_t *ptr = codegen_lvalue(cg, expr);
            return codegen_load_lvalue(cg, expr, expr->type, ptr, "subscript");
        }
        
        case AST_MEMBER_EXPR: {
            codegen_place_t place;
            return codegen_place(cg, expr, &place) ? codegen_place_load(cg, expr->type, &place, "member") : NULL;
        }
        
        case AST_CAST_EXPR: {
            anvil_value_t *val = codegen_expr(cg, expr->data.cast_expr.expr);
            mcc_type_t *from = expr->data.cast_expr.expr->type;
            mcc_type_t *to = expr->data.cast_expr.target_type;
            return codegen_convert_value(cg, val, from, to, "cast");
        }
        
        case AST_SIZEOF_EXPR: {
            size_t size;
            if (expr->data.sizeof_expr.type_arg) {
                size = mcc_type_sizeof(expr->data.sizeof_expr.type_arg);
            } else if (expr->data.sizeof_expr.expr_arg) {
                size = mcc_type_sizeof(expr->data.sizeof_expr.expr_arg->type);
            } else {
                size = 0;
            }
            return codegen_const_int_for_mcc_type(cg, expr->type, (int64_t)size);
        }

        case AST_ALIGNOF_EXPR: {
            mcc_type_t *type = expr->data.alignof_expr.type_arg;
            if (!type && expr->data.alignof_expr.expr_arg)
                type = expr->data.alignof_expr.expr_arg->type;
            if (!type) return NULL;
            size_t align = mcc_type_alignof(type);
            return codegen_const_int_for_mcc_type(cg, expr->type,
                                                  (int64_t)align);
        }
        
        case AST_COMMA_EXPR:
            codegen_expr(cg, expr->data.comma_expr.left);
            return codegen_expr(cg, expr->data.comma_expr.right);

        case AST_STMT_EXPR: {
            /* GNU statement expression: evaluate each inner statement as
             * usual, then return the value of the last expression statement.
             * Non-expression last statements (and empty bodies) yield a
             * void/null result, matching GCC/Clang. */
            mcc_ast_node_t *stmt = expr->data.stmt_expr.stmt;
            if (!stmt || stmt->kind != AST_COMPOUND_STMT) return NULL;

            size_t n = stmt->data.compound_stmt.num_stmts;
            anvil_value_t *last_val = NULL;
            for (size_t i = 0; i < n; i++) {
                mcc_ast_node_t *s = stmt->data.compound_stmt.stmts[i];
                bool is_last = (i + 1 == n);
                if (is_last && s && s->kind == AST_EXPR_STMT &&
                    s->data.expr_stmt.expr) {
                    last_val = codegen_expr(cg, s->data.expr_stmt.expr);
                } else {
                    codegen_stmt(cg, s);
                }
            }
            return last_val;
        }

        case AST_GENERIC_EXPR:
            /* The controlling expression of _Generic is not evaluated.  Sema
             * records the unique selected association; emit only that arm. */
            return codegen_expr(cg, expr->data.generic_expr.selected_expr);

        case AST_COMPOUND_LIT: {
            anvil_value_t *object = codegen_lvalue(cg, expr);
            return object ? codegen_load_object(cg, expr->data.compound_lit.type,
                                                object, "compound.value")
                          : NULL;
        }

        default:
            /* Never drop an expression silently: callers would otherwise
             * skip the store and miscompile without a diagnostic. */
            mcc_error_at(cg->mcc_ctx, expr->location,
                         "code generation is not implemented for this expression");
            return NULL;
    }
}

static anvil_value_t *codegen_lvalue_node(mcc_codegen_t *cg, mcc_ast_node_t *expr);

/* The address an lvalue or a function designator stands for.  An lvalue
 * always has one: a form left without one is reported, so that a caller
 * never skips a store or an address without a diagnostic. */
anvil_value_t *codegen_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    if (!expr)
        return NULL;
    int errors = mcc_reported_error_count(cg->mcc_ctx);
    anvil_value_t *address = codegen_lvalue_node(cg, expr);
    return address ? address : codegen_report_unimplemented(cg, errors, expr, "lvalue");
}

static anvil_value_t *codegen_lvalue_node(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    
    switch (expr->kind) {
        case AST_IDENT_EXPR: {
            const char *name = expr->data.ident_expr.name;
            mcc_symbol_t *sym = expr->data.ident_expr.symbol;
            
            anvil_value_t *ptr = codegen_find_local_object(cg, sym, name);
            if (ptr) return ptr;

            /* &f is the function's address, the value of its designator. */
            if (sym && sym->kind == SYM_FUNC)
                return codegen_function_designator(cg, expr);
            
            /* Global variable - return global reference */
            if (sym && sym->kind == SYM_VAR)
                return codegen_global_address(cg, sym, name, false);
            
            return NULL;
        }
        
        case AST_UNARY_EXPR:
            if (expr->data.unary_expr.op == UNOP_DEREF) {
                return codegen_expr(cg, expr->data.unary_expr.operand);
            }
            return NULL;

        case AST_GENERIC_EXPR:
            /* An lvalue when its selected association is one (C11 6.5.1.1p4). */
            return expr->data.generic_expr.selected_expr ? codegen_lvalue_node(cg, expr->data.generic_expr.selected_expr) : NULL;
            
        case AST_SUBSCRIPT_EXPR: {
            /* A typed GEP's first index steps over objects of the source type;
             * subsequent indices descend aggregates.  An array lvalue is a
             * pointer to the complete array object, so use {0, index}.  A C
             * pointer value already points at an element, so a single index
             * is the correct walk. */
            mcc_ast_node_t *array_expr = expr->data.subscript_expr.array;
            mcc_type_t *array_type = mcc_type_through_typedefs(codegen_expr_object_type(cg, array_expr));

            anvil_value_t *base;
            if (!array_type) return NULL;

            /* Runtime-sized elements, or an array with a runtime dimension:
             * scale by the element's runtime count. */
            if (array_type->kind == TYPE_ARRAY && mcc_type_has_vla(array_type))
                return codegen_vla_subscript(cg, array_type->data.array.element,
                                             codegen_lvalue(cg, array_expr),
                                             expr->data.subscript_expr.index);
            if (array_type->kind == TYPE_POINTER &&
                mcc_type_has_vla(array_type->data.pointer.pointee))
                return codegen_vla_subscript(cg, array_type->data.pointer.pointee,
                                             codegen_expr(cg, array_expr),
                                             expr->data.subscript_expr.index);

            anvil_value_t *index = codegen_expr(cg, expr->data.subscript_expr.index);
            if (!index) return NULL;

            if (array_type && array_type->kind == TYPE_ARRAY) {
                base = codegen_lvalue(cg, array_expr);

                anvil_value_t *indices[] = {
                    anvil_const_i64(cg->anvil_ctx, 0), index
                };
                return anvil_build_gep(cg->anvil_ctx,
                                       codegen_type(cg, array_type), base,
                                       indices, 2, "arr.idx");
            } else {
                base = codegen_expr(cg, array_expr);
                if (array_type->kind != TYPE_POINTER) return NULL;
                return anvil_build_gep(cg->anvil_ctx,
                    codegen_type(cg, array_type->data.pointer.pointee), base,
                    &index, 1, "arr.idx");
            }
        }
        
        case AST_COMPOUND_LIT: {
            /* C99 6.5.2.5: an unnamed object with automatic storage in the
             * enclosing block, initialized like a declaration. */
            mcc_type_t *type = expr->data.compound_lit.type;
            anvil_value_t *object = codegen_entry_alloca(
                cg, codegen_type(cg, type), "compound.lit");
            if (!object ||
                !codegen_init_object(cg, type, object,
                                     expr->data.compound_lit.init))
                return NULL;
            return object;
        }

        case AST_MEMBER_EXPR: {
            codegen_place_t place;
            if (!codegen_place(cg, expr, &place))
                return NULL;
            if (place.bitfield) {
                mcc_error_at(cg->mcc_ctx, expr->location, "a bit-field has no address");
                return NULL;
            }
            return place.pointer;
        }
        
        default:
            return NULL;
    }
}

/* Convert value to boolean for conditional branch.
 * Avoids redundant CMP_NE when value is already boolean (comparison result).
 */
anvil_value_t *codegen_to_bool(mcc_codegen_t *cg, anvil_value_t *val)
{
    if (!val) return NULL;

    /* Check if value is already boolean (comparison result) */
    if (anvil_value_is_bool(val)) {
        return val;
    }

    /* Not a boolean; compare with zero of the same Anvil type so the
     * backend isn't handed a cmp_ne(i64, i32) or cmp_ne(ptr, i32). */
    anvil_type_t *t = anvil_value_get_type(val);
    if (anvil_type_is_floating(t)) {
        anvil_value_t *zero = anvil_type_size(t) == 4
            ? anvil_const_f32(cg->anvil_ctx, 0.0f)
            : anvil_const_f64(cg->anvil_ctx, 0.0);
        return anvil_build_fcmp(cg->anvil_ctx, ANVIL_FCMP_UNE,
                                val, zero, "tobool");
    }
    anvil_value_t *zero = anvil_type_is_pointer(t)
        ? anvil_const_null(cg->anvil_ctx, t)
        : codegen_const_int_for_type(cg, t, 0);
    return anvil_build_cmp_ne(cg->anvil_ctx, val, zero, "tobool");
}
