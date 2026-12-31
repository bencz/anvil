/*
 * ANVIL - Value and instruction implementation
 */

#include "anvil/anvil_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

anvil_value_t *anvil_value_create(anvil_ctx_t *ctx, anvil_val_kind_t kind,
                                   anvil_type_t *type, const char *name)
{
    if (!ctx || (type && type->owner_ctx != ctx)) return NULL;
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before creating IR values");
        return NULL;
    }
    if (ctx->next_value_id == UINT32_MAX) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                        "IR value ID space is exhausted");
        return NULL;
    }

    anvil_value_t *val = anvil_ctx_calloc(ctx, 1, sizeof(anvil_value_t));
    if (!val) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Out of memory creating value");
        return NULL;
    }

    val->kind = kind;
    val->type = type;
    val->owner_ctx = ctx;
    val->name = name ? anvil_ctx_strdup(ctx, name) : NULL;
    if (name && !val->name) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                        "Out of memory copying value name");
        free(val);
        return NULL;
    }
    val->id = ctx->next_value_id++;
    anvil_ctx_freeze_target(ctx);
    val->ctx_next_owned = ctx->owned_values;
    ctx->owned_values = val;

    return val;
}

static bool value_is_constant(const anvil_value_t *value)
{
    if (!value) return false;
    return value->kind >= ANVIL_VAL_CONST_INT &&
           value->kind <= ANVIL_VAL_CONST_GEP;
}

static anvil_value_t *constant_register(anvil_ctx_t *ctx, anvil_value_t *value)
{
    if (!ctx || !value || value->owner_ctx != ctx || !value_is_constant(value)) {
        return NULL;
    }
    return value;
}

static void value_clear_payload(anvil_value_t *value)
{
    if (!value) return;
    if (value->kind == ANVIL_VAL_CONST_STRING) {
        free((void *)value->data.str);
        value->data.str = NULL;
    } else if (value->kind == ANVIL_VAL_CONST_DECIMAL) {
        free(value->data.decimal);
        value->data.decimal = NULL;
    } else if (value->kind == ANVIL_VAL_CONST_ARRAY ||
               value->kind == ANVIL_VAL_CONST_STRUCT) {
        free(value->data.aggregate.elements);
        value->data.aggregate.elements = NULL;
        value->data.aggregate.num_elements = 0;
    } else if (value->kind == ANVIL_VAL_CONST_GEP) {
        free(value->data.reloc.indices);
        value->data.reloc.indices = NULL;
        value->data.reloc.num_indices = 0;
    }
}

static void value_free(anvil_value_t *value)
{
    if (!value) return;
    value_clear_payload(value);
    free(value->name);
    free(value);
}

/* Constructors publish values to the context registry immediately so every
 * partial object remains destroyable.  A failed constructor still owns the
 * newest registry node exclusively; unlink and destroy it instead of leaving
 * an unreachable malformed/tombstone constant behind. */
static void value_discard_new(anvil_ctx_t *ctx, anvil_value_t *value)
{
    if (!ctx || !value || ctx->owned_values != value) return;
    ctx->owned_values = value->ctx_next_owned;
    value->ctx_next_owned = NULL;
    value_free(value);
}

void anvil_value_free_all(anvil_ctx_t *ctx)
{
    if (!ctx) return;
    anvil_value_t *value = ctx->owned_values;
    ctx->owned_values = NULL;
    while (value) {
        anvil_value_t *next = value->ctx_next_owned;
        value_free(value);
        value = next;
    }
}

void anvil_ir_free_all(anvil_ctx_t *ctx)
{
    if (!ctx) return;
    anvil_instr_t *instr = ctx->owned_instrs;
    ctx->owned_instrs = NULL;
    while (instr) {
        anvil_instr_t *next = instr->ctx_next_owned;
        free(instr->operands);
        free(instr->phi_blocks);
        free(instr->switch_blocks);
        free(instr->branch_weights);
        free(instr->call_arg_attrs);
        free(instr);
        instr = next;
    }

    anvil_block_t *block = ctx->owned_blocks;
    ctx->owned_blocks = NULL;
    while (block) {
        anvil_block_t *next = block->ctx_next_owned;
        free(block->name);
        free(block->preds);
        free(block->succs);
        free(block);
        block = next;
    }
}

anvil_instr_t *anvil_instr_create(anvil_ctx_t *ctx, anvil_op_t op,
                                   anvil_type_t *type, const char *name)
{
    if (!ctx) return NULL;
    
    anvil_instr_t *instr = anvil_ctx_calloc(ctx, 1, sizeof(anvil_instr_t));
    if (!instr) return NULL;
    
    instr->op = op;
    instr->owner_ctx = ctx;
    
    /* Create result value if not void */
    if (type && type->kind != ANVIL_TYPE_VOID) {
        instr->result = anvil_value_create(ctx, ANVIL_VAL_INSTR, type, name);
        if (!instr->result) {
            free(instr);
            return NULL;
        }
        instr->result->data.instr = instr;
    }
    instr->ctx_next_owned = ctx->owned_instrs;
    ctx->owned_instrs = instr;
    return instr;
}

void anvil_instr_discard_new(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    if (!ctx || !instr || instr->parent || ctx->owned_instrs != instr) return;
    ctx->owned_instrs = instr->ctx_next_owned;
    instr->ctx_next_owned = NULL;
    if (instr->result) value_discard_new(ctx, instr->result);
    free(instr->operands);
    free(instr->phi_blocks);
    free(instr->switch_blocks);
    free(instr->branch_weights);
    free(instr->call_arg_attrs);
    free(instr);
}

bool anvil_instr_reserve_operands(anvil_instr_t *instr, size_t needed)
{
    if (!instr || !instr->owner_ctx) return false;
    if (needed <= instr->operands_capacity) return true;
    if (needed > SIZE_MAX / sizeof(*instr->operands)) {
        anvil_set_error(instr->owner_ctx, ANVIL_ERR_NOMEM,
                        "Instruction operand count overflow");
        return false;
    }
    size_t capacity = instr->operands_capacity ? instr->operands_capacity : 4;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    anvil_value_t **new_ops = anvil_ctx_realloc(
        instr->owner_ctx, instr->operands, capacity * sizeof(*new_ops));
    if (!new_ops) return false;
    instr->operands = new_ops;
    instr->operands_capacity = capacity;
    return true;
}

bool anvil_instr_add_operands(anvil_instr_t *instr,
                              anvil_value_t *const *values,
                              size_t count)
{
    if (!instr || (count > 0 && !values) ||
        count > SIZE_MAX - instr->num_operands) {
        if (instr && instr->owner_ctx) {
            anvil_set_error(instr->owner_ctx, ANVIL_ERR_INVALID_ARG,
                            "Invalid instruction operands");
        }
        return false;
    }
    size_t needed = instr->num_operands + count;
    if (!anvil_instr_reserve_operands(instr, needed)) return false;
    if (count > 0) {
        memcpy(&instr->operands[instr->num_operands], values,
               count * sizeof(*values));
    }
    instr->num_operands = needed;
    return true;
}

bool anvil_instr_add_operand(anvil_instr_t *instr, anvil_value_t *val)
{
    return anvil_instr_add_operands(instr, &val, 1);
}

void anvil_block_append_prepared(anvil_block_t *block, anvil_instr_t *instr)
{
    instr->parent = block;
    instr->owner_module = block->owner_module;
    instr->prev = block->last;
    instr->next = NULL;
    if (block->last)
        block->last->next = instr;
    else
        block->first = instr;

    block->last = instr;
    if (instr->result)
        instr->result->owner_module = block->owner_module;
}

bool anvil_instr_insert(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    if (!ctx || !instr || instr->owner_ctx != ctx || !ctx->insert_block) {
        if (ctx) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                            "IR builder has no valid insertion block");
        }
        return false;
    }
    if (instr->parent) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                        "Instruction is already inserted");
        return false;
    }
    for (size_t i = 0; i < instr->num_operands; i++) {
        if (!anvil_sem_global_operand_allowed(instr->operands[i], instr->op, i)) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "Global %s used as a value: a global names its storage; take its address with a GEP",
                            instr->operands[i]->name ? instr->operands[i]->name : "<anon>");
            return false;
        }
    }
    
    anvil_block_t *block = ctx->insert_block;
    if (!block->owner_module || block->owner_module->ctx != ctx ||
        !block->parent || block->parent->parent != block->owner_module) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Insertion block belongs to another context");
        return false;
    }
    instr->parent = block;
    instr->owner_module = block->owner_module;

    anvil_instr_t *point = ctx->insert_point;
    if (point && point->parent != block) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                        "Insertion cursor is outside the insertion block");
        instr->parent = NULL;
        instr->owner_module = NULL;
        return false;
    }
    /* Optimizations may unlink the old cursor while retaining ownership.
     * Public insertion semantics are append-at-current-block, so recover in
     * O(1) from a tombstoned cursor using the live tail. */
    if (point != block->last) {
        point = block->last;
        ctx->insert_point = point;
    }
    if (!point) {
        instr->next = block->first;
        if (block->first) block->first->prev = instr;
        block->first = instr;
        if (!block->last) block->last = instr;
    } else {
        instr->prev = point;
        instr->next = point->next;
        if (point->next) point->next->prev = instr;
        point->next = instr;
        if (block->last == point) block->last = instr;
    }
    ctx->insert_point = instr;
    if (!anvil_debug_loc_known(instr->loc))
        instr->loc = ctx->debug_loc;
    if (instr->result)
        instr->result->owner_module = block->parent->parent;
    return true;
}

bool anvil_value_is_global(const anvil_value_t *val)
{
    return val && val->kind == ANVIL_VAL_GLOBAL;
}

anvil_module_t *anvil_value_get_module(const anvil_value_t *val)
{
    return val && val->owner_module && !val->owner_module->destroyed
        ? val->owner_module : NULL;
}

/* Constants */
anvil_value_t *anvil_const_i1(anvil_ctx_t *ctx, bool val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT,
                                          ctx->type_i1, NULL);
    if (v) v->data.u = val ? 1 : 0;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_i8(anvil_ctx_t *ctx, int8_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_i8, NULL);
    if (v) v->data.i = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_i16(anvil_ctx_t *ctx, int16_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_i16, NULL);
    if (v) v->data.i = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_i32(anvil_ctx_t *ctx, int32_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_i32, NULL);
    if (v) v->data.i = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_i64(anvil_ctx_t *ctx, int64_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_i64, NULL);
    if (v) v->data.i = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_u8(anvil_ctx_t *ctx, uint8_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_u8, NULL);
    if (v) v->data.u = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_u16(anvil_ctx_t *ctx, uint16_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_u16, NULL);
    if (v) v->data.u = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_u32(anvil_ctx_t *ctx, uint32_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_u32, NULL);
    if (v) v->data.u = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_u64(anvil_ctx_t *ctx, uint64_t val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_INT, ctx->type_u64, NULL);
    if (v) v->data.u = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_f32(anvil_ctx_t *ctx, float val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_FLOAT, ctx->type_f32, NULL);
    if (v) v->data.f = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_f64(anvil_ctx_t *ctx, double val)
{
    if (!ctx) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_FLOAT, ctx->type_f64, NULL);
    if (v) v->data.f = val;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_float_rounded(anvil_ctx_t *ctx, anvil_type_t *type, double value)
{
    if (!ctx) return NULL;
    if (!type || (type->kind != ANVIL_TYPE_F32 && type->kind != ANVIL_TYPE_F64)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "A rounded floating constant is an f32 or an f64");
        return NULL;
    }
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_FLOAT, type, NULL);
    if (v) v->data.f = anvil_ctx_round_float(ctx, value, type->size);
    return constant_register(ctx, v);
}

static bool decimal_literal_is_valid(const char *digits, unsigned precision,
                                     unsigned scale)
{
    if (!digits || !*digits) return false;

    const char *p = digits;
    if (*p == '+' || *p == '-') p++;

    size_t digit_count = 0;
    size_t integer_digits = 0;
    size_t fractional_digits = 0;
    bool saw_digit = false;
    bool saw_dot = false;
    for (; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            saw_digit = true;
            digit_count++;
            if (saw_dot) {
                fractional_digits++;
            } else {
                integer_digits++;
            }
            if (digit_count > precision) return false;
            continue;
        }
        if (*p == '.' && !saw_dot) {
            saw_dot = true;
            continue;
        }
        return false;
    }

    return saw_digit && fractional_digits <= scale &&
           integer_digits <= precision - scale;
}

bool anvil_decimal_constant_bytes(const anvil_type_t *type, const char *literal, unsigned char *out)
{
    if (!type || type->kind != ANVIL_TYPE_DECIMAL || !literal ||
        !decimal_literal_is_valid(literal, type->data.decimal.precision, type->data.decimal.scale))
        return false;
    unsigned precision = type->data.decimal.precision;
    unsigned scale = type->data.decimal.scale;
    bool negative = literal[0] == '-';
    const char *p = literal + (literal[0] == '-' || literal[0] == '+');
    const char *dot = strchr(p, '.');
    size_t integer_length = dot ? (size_t)(dot - p) : strlen(p);
    const char *fraction = dot ? dot + 1 : "";
    size_t fraction_length = strlen(fraction);
    /* Digit i of the value, the most significant first, `precision` of them: the integer part right-aligned before
     * the point, the fraction left-aligned after it. */
    bool zero = true;
    for (const char *c = p; *c; c++)
        if (*c >= '1' && *c <= '9')
            zero = false;
    negative = negative && !zero && type->data.decimal.is_signed;
    unsigned integer_digits = precision - scale;
    memset(out, 0, type->size);
    for (unsigned i = 0; i < precision; i++) {
        unsigned digit = 0;
        if (i < integer_digits) {
            size_t from_end = integer_digits - i;
            if (from_end <= integer_length)
                digit = (unsigned)(p[integer_length - from_end] - '0');
        } else if (i - integer_digits < fraction_length)
            digit = (unsigned)(fraction[i - integer_digits] - '0');
        if (type->data.decimal.encoding == ANVIL_DECIMAL_PACKED) {
            size_t nibble = (type->size * 2 - 1 - precision) + i;
            out[nibble / 2] |= (unsigned char)(nibble % 2 == 0 ? digit << ANVIL_DECIMAL_NIBBLE_BITS : digit);
        } else {
            unsigned zone = type->data.decimal.encoding == ANVIL_DECIMAL_ZONED ? ANVIL_DECIMAL_IBM_ZONE : ANVIL_DECIMAL_ASCII_ZONE;
            out[i] = (unsigned char)(zone << ANVIL_DECIMAL_NIBBLE_BITS | digit);
        }
    }
    if (type->data.decimal.encoding == ANVIL_DECIMAL_PACKED) {
        unsigned sign = !type->data.decimal.is_signed ? ANVIL_DECIMAL_SIGN_UNSIGNED : negative ? ANVIL_DECIMAL_SIGN_MINUS : ANVIL_DECIMAL_SIGN_PLUS;
        out[type->size - 1] = (unsigned char)((out[type->size - 1] & 0xF0u) | sign);
    } else if (type->data.decimal.is_signed) {
        unsigned zone = type->data.decimal.encoding == ANVIL_DECIMAL_ZONED ? (negative ? ANVIL_DECIMAL_SIGN_MINUS : ANVIL_DECIMAL_SIGN_PLUS)
                                                                         : (negative ? ANVIL_DECIMAL_ASCII_MINUS_ZONE : ANVIL_DECIMAL_ASCII_ZONE);
        out[precision - 1] = (unsigned char)(zone << ANVIL_DECIMAL_NIBBLE_BITS | (out[precision - 1] & 0x0Fu));
    }
    return true;
}

const char *const anvil_decimal_routine_names[ANVIL_DECIMAL_ROUTINES] = {
    [ANVIL_DECIMAL_ADD] = "__anvil_decimal_add",         [ANVIL_DECIMAL_SUB] = "__anvil_decimal_sub",
    [ANVIL_DECIMAL_MUL] = "__anvil_decimal_mul",         [ANVIL_DECIMAL_DIV] = "__anvil_decimal_div",
    [ANVIL_DECIMAL_MOVE] = "__anvil_decimal_move",       [ANVIL_DECIMAL_COMPARE] = "__anvil_decimal_compare",
    [ANVIL_DECIMAL_TO_INT] = "__anvil_decimal_to_int",   [ANVIL_DECIMAL_FROM_INT] = "__anvil_decimal_from_int",
};

anvil_decimal_routine_t anvil_decimal_routine_of(const char *name)
{
    for (int routine = 0; name && routine < ANVIL_DECIMAL_ROUTINES; routine++)
        if (strcmp(name, anvil_decimal_routine_names[routine]) == 0)
            return (anvil_decimal_routine_t)routine;
    return ANVIL_DECIMAL_ROUTINES;
}

bool anvil_decimal_call_operands(const anvil_instr_t *call, anvil_decimal_routine_t routine, anvil_decimal_operand_t *operands)
{
    unsigned count = anvil_decimal_operand_count(routine);
    bool takes_integer = routine == ANVIL_DECIMAL_FROM_INT;
    if (call->op != ANVIL_OP_CALL || call->num_operands != 1 + 2 * count + takes_integer || !call->result)
        return false;
    for (unsigned i = 0; i < count; i++) {
        const anvil_value_t *descriptor = call->operands[2 + 2 * i];
        if (descriptor->kind != ANVIL_VAL_CONST_INT)
            return false;
        operands[i] = anvil_decimal_operand_of((uint32_t)descriptor->data.i);
    }
    return true;
}

uint32_t anvil_decimal_descriptor(const anvil_type_t *type)
{
    return type->data.decimal.precision | type->data.decimal.scale << ANVIL_DECIMAL_DESC_SCALE_SHIFT |
           (uint32_t)type->data.decimal.encoding << ANVIL_DECIMAL_DESC_ENCODING_SHIFT |
           (type->data.decimal.is_signed ? ANVIL_DECIMAL_DESC_SIGNED : 0u);
}

typedef struct {
    const anvil_value_t *value;
    unsigned char state; /* 1 = visiting, 2 = complete */
} constant_mark_t;

typedef struct {
    const anvil_value_t *value;
    const anvil_type_t *expected_type;
    size_t next_child;
    bool entered;
} constant_frame_t;

static constant_mark_t *constant_mark_find(constant_mark_t *table,
                                           size_t capacity,
                                           const anvil_value_t *value)
{
    size_t index = (size_t)anvil_hash_mix64((uintptr_t)value) & (capacity - 1);
    while (table[index].value && table[index].value != value) {
        index = (index + 1) & (capacity - 1);
    }
    return &table[index];
}

static bool constant_marks_grow(anvil_ctx_t *ctx,
                                constant_mark_t **table,
                                size_t *capacity)
{
    if (*capacity > SIZE_MAX / 2 ||
        *capacity * 2 > SIZE_MAX / sizeof(constant_mark_t)) {
        return false;
    }
    size_t new_capacity = *capacity * 2;
    constant_mark_t *new_table =
        anvil_ctx_calloc(ctx, new_capacity, sizeof(*new_table));
    if (!new_table) return false;

    for (size_t i = 0; i < *capacity; i++) {
        if ((*table)[i].value) {
            constant_mark_t *slot = constant_mark_find(new_table, new_capacity,
                                                        (*table)[i].value);
            *slot = (*table)[i];
        }
    }
    free(*table);
    *table = new_table;
    *capacity = new_capacity;
    return true;
}

static bool constant_leaf_is_well_typed(const anvil_value_t *value)
{
    switch (value->kind) {
        case ANVIL_VAL_CONST_INT:
            return anvil_type_is_integer(value->type) &&
                   (value->type->kind != ANVIL_TYPE_I1 ||
                    value->data.u <= 1);
        case ANVIL_VAL_CONST_FLOAT:
            return anvil_type_is_floating(value->type);
        case ANVIL_VAL_CONST_DECIMAL:
            return value->type->kind == ANVIL_TYPE_DECIMAL &&
                   decimal_literal_is_valid(
                       value->data.decimal,
                       value->type->data.decimal.precision,
                       value->type->data.decimal.scale);
        case ANVIL_VAL_CONST_NULL:
            return value->type->kind == ANVIL_TYPE_PTR;
        case ANVIL_VAL_CONST_STRING:
            return value->data.str && value->type->kind == ANVIL_TYPE_PTR &&
                   value->type->data.pointee &&
                   (value->type->data.pointee->kind == ANVIL_TYPE_I8 || value->type->data.pointee->kind == ANVIL_TYPE_U8);
        case ANVIL_VAL_CONST_ZERO:
            return (value->type->kind == ANVIL_TYPE_ARRAY || value->type->kind == ANVIL_TYPE_STRUCT) && anvil_sem_type_is_sized(value->type);
        default:
            return false;
    }
}

static bool constant_symbol_addr_is_well_typed(const anvil_value_t *value)
{
    const anvil_value_t *symbol = value->data.reloc.symbol;
    if (!symbol || !value->owner_module ||
        symbol->owner_module != value->owner_module ||
        symbol->owner_ctx != value->owner_ctx ||
        !symbol->name ||
        anvil_module_lookup_symbol(value->owner_module, symbol->name) != symbol ||
        value->data.reloc.base || value->data.reloc.indices ||
        value->data.reloc.num_indices != 0 ||
        value->data.reloc.addend != 0 || !value->data.reloc.source_type ||
        value->type->kind != ANVIL_TYPE_PTR) return false;
    if (symbol->kind == ANVIL_VAL_FUNC) {
        return symbol->data.func &&
               symbol->data.func->parent == value->owner_module &&
               symbol->type && symbol->type->kind == ANVIL_TYPE_PTR &&
               symbol->type->data.pointee == value->data.reloc.source_type &&
               anvil_types_equal(value->type, symbol->type);
    }
    return symbol->kind == ANVIL_VAL_GLOBAL &&
           symbol->type == value->data.reloc.source_type &&
           anvil_types_equal(value->type->data.pointee, symbol->type);
}

static bool reloc_addend_fits_target(const anvil_ctx_t *ctx, int64_t addend);

static bool constant_gep_is_well_typed(const anvil_value_t *value)
{
    const anvil_value_t *base = value->data.reloc.base;
    /* With no index the GEP is a pointer cast: same address, new type, so
     * its source may be unsized (a function's address viewed as another
     * function pointer type). */
    bool is_cast = value->data.reloc.num_indices == 0 &&
                   !value->data.reloc.indices;
    if (!base || !value->owner_module ||
        (base->kind != ANVIL_VAL_CONST_SYMBOL_ADDR &&
         base->kind != ANVIL_VAL_CONST_GEP) ||
        base->owner_module != value->owner_module ||
        base->owner_ctx != value->owner_ctx ||
        base->data.reloc.symbol != value->data.reloc.symbol ||
        !value->data.reloc.source_type ||
        (!is_cast && !anvil_sem_type_is_sized(value->data.reloc.source_type)) ||
        value->data.reloc.source_type->owner_ctx != value->owner_ctx ||
        !base->type || base->type->kind != ANVIL_TYPE_PTR ||
        !anvil_types_equal(base->type->data.pointee,
                           value->data.reloc.source_type) ||
        !value->type || value->type->kind != ANVIL_TYPE_PTR ||
        value->type->owner_ctx != value->owner_ctx ||
        (!is_cast &&
         (value->data.reloc.num_indices == 0 ||
          !value->data.reloc.indices ||
          value->data.reloc.num_indices >
              SIZE_MAX / sizeof(*value->data.reloc.indices)))) return false;

    anvil_type_t *current = value->data.reloc.source_type;
    int64_t addend = base->data.reloc.addend;
    for (size_t i = 0; i < value->data.reloc.num_indices; i++) {
        anvil_value_t *index = value->data.reloc.indices[i];
        anvil_gep_step_t step;
        int64_t step_offset;
        if (!index || index->owner_ctx != value->owner_ctx ||
            index->owner_module || index->kind != ANVIL_VAL_CONST_INT ||
            !constant_leaf_is_well_typed(index) ||
            !anvil_gep_analyze_step(&current, index, i, &step) ||
            !anvil_gep_const_step_offset(&step, index, &step_offset) ||
            !anvil_gep_accumulate_offset(&addend, step_offset)) return false;
    }
    return reloc_addend_fits_target(value->owner_ctx, addend) &&
           (is_cast || anvil_types_equal(value->type->data.pointee, current)) &&
           addend == value->data.reloc.addend;
}

static anvil_const_dag_status_t check_constant_dag_impl(
    const anvil_value_t *value, anvil_ctx_t *ctx,
    const anvil_module_t *required_module)
{
    if (!value || !ctx) return ANVIL_CONST_DAG_INVALID;

    size_t marks_capacity = 16;
    size_t marks_count = 0;
    constant_mark_t *marks =
        anvil_ctx_calloc(ctx, marks_capacity, sizeof(*marks));
    constant_frame_t *frames = anvil_ctx_malloc(ctx, 16 * sizeof(*frames));
    size_t frames_capacity = frames ? 16 : 0;
    size_t frames_count = 0;
    bool valid = marks && frames;
    bool oom = !valid;

    if (valid) {
        frames[frames_count++] = (constant_frame_t){ value, value->type, 0, false };
    }

    while (valid && frames_count > 0) {
        constant_frame_t *frame = &frames[frames_count - 1];
        const anvil_value_t *cur = frame->value;

        if (!frame->entered) {
            if (!cur || !value_is_constant(cur) || !cur->type ||
                cur->owner_ctx != ctx || cur->type->owner_ctx != ctx ||
                (cur->owner_module && cur->owner_module->destroyed) ||
                (cur->owner_module && required_module &&
                 cur->owner_module != required_module) ||
                !anvil_types_equal(cur->type, frame->expected_type)) {
                valid = false;
                break;
            }

            constant_mark_t *mark = constant_mark_find(marks, marks_capacity, cur);
            if (mark->value) {
                if (mark->state == 1) valid = false;
                frames_count--;
                continue;
            }
            if ((marks_count + 1) * 2 >= marks_capacity) {
                if (!constant_marks_grow(ctx, &marks, &marks_capacity)) {
                    valid = false;
                    oom = true;
                    break;
                }
                mark = constant_mark_find(marks, marks_capacity, cur);
            }
            mark->value = cur;
            mark->state = 1;
            marks_count++;

            if (cur->kind >= ANVIL_VAL_CONST_INT &&
                cur->kind <= ANVIL_VAL_CONST_ZERO) {
                if (cur->owner_module || !constant_leaf_is_well_typed(cur)) {
                    valid = false;
                    break;
                }
                mark->state = 2;
                frames_count--;
                continue;
            }

            if (cur->kind == ANVIL_VAL_CONST_SYMBOL_ADDR) {
                if (!constant_symbol_addr_is_well_typed(cur)) valid = false;
                mark->state = 2;
                frames_count--;
                continue;
            }

            if (cur->kind == ANVIL_VAL_CONST_GEP) {
                if (!constant_gep_is_well_typed(cur)) {
                    valid = false;
                    break;
                }
                frame->entered = true;
                continue;
            }

            bool is_array = cur->kind == ANVIL_VAL_CONST_ARRAY;
            bool is_struct = cur->kind == ANVIL_VAL_CONST_STRUCT;
            size_t expected_count = is_array
                ? (cur->type->kind == ANVIL_TYPE_ARRAY
                       ? cur->type->data.array.count : SIZE_MAX)
                : (is_struct && cur->type->kind == ANVIL_TYPE_STRUCT &&
                   cur->type->data.struc.complete
                       ? (cur->type->data.struc.is_union
                              ? (cur->data.aggregate.union_member <
                                     cur->type->data.struc.num_fields ? 1 : SIZE_MAX)
                              : cur->type->data.struc.num_fields)
                       : SIZE_MAX);
            if ((!is_array && !is_struct) ||
                cur->data.aggregate.num_elements != expected_count ||
                (cur->data.aggregate.num_elements > 0 &&
                 !cur->data.aggregate.elements) ||
                cur->data.aggregate.num_elements >
                    SIZE_MAX / sizeof(anvil_value_t *)) {
                valid = false;
                break;
            }

            const anvil_module_t *aggregate_module = NULL;
            for (size_t i = 0; i < cur->data.aggregate.num_elements; i++) {
                const anvil_value_t *child = cur->data.aggregate.elements[i];
                if (!child) { valid = false; break; }
                if (child->owner_module) {
                    if (aggregate_module &&
                        aggregate_module != child->owner_module) {
                        valid = false;
                        break;
                    }
                    aggregate_module = child->owner_module;
                }
            }
            if (!valid || cur->owner_module != aggregate_module) {
                valid = false;
                break;
            }
            frame->entered = true;
        }

        size_t child_count = cur->kind == ANVIL_VAL_CONST_GEP
                                 ? 1 : cur->data.aggregate.num_elements;
        if (frame->next_child == child_count) {
            constant_mark_t *mark = constant_mark_find(marks, marks_capacity, cur);
            mark->state = 2;
            frames_count--;
            continue;
        }

        size_t child_index = frame->next_child++;
        const anvil_value_t *child = cur->kind == ANVIL_VAL_CONST_GEP
            ? cur->data.reloc.base
            : cur->data.aggregate.elements[child_index];
        const anvil_type_t *expected_type;
        if (cur->kind == ANVIL_VAL_CONST_GEP) {
            expected_type = child ? child->type : NULL;
        } else if (cur->kind == ANVIL_VAL_CONST_ARRAY) {
            expected_type = cur->type->data.array.elem;
        } else if (cur->type->data.struc.is_union) {
            expected_type = cur->type->data.struc.fields[cur->data.aggregate.union_member];
        } else {
            expected_type = cur->type->data.struc.fields[child_index];
        }
        if (frames_count == frames_capacity) {
            if (frames_capacity > SIZE_MAX / 2 ||
                frames_capacity * 2 > SIZE_MAX / sizeof(*frames)) {
                valid = false;
                break;
            }
            size_t new_capacity = frames_capacity * 2;
            constant_frame_t *grown =
                anvil_ctx_realloc(ctx, frames,
                                  new_capacity * sizeof(*frames));
            if (!grown) {
                valid = false;
                oom = true;
                break;
            }
            frames = grown;
            frames_capacity = new_capacity;
        }
        frames[frames_count++] = (constant_frame_t){
            child, expected_type, 0, false
        };
    }

    free(frames);
    free(marks);
    return valid ? ANVIL_CONST_DAG_VALID
                 : (oom ? ANVIL_CONST_DAG_NOMEM
                        : ANVIL_CONST_DAG_INVALID);
}

anvil_const_dag_status_t
anvil_value_check_constant_dag(const anvil_value_t *value, anvil_ctx_t *ctx)
{
    return check_constant_dag_impl(value, ctx, NULL);
}

anvil_const_dag_status_t anvil_value_check_constant_dag_for_module(
    const anvil_value_t *value, anvil_ctx_t *ctx,
    const anvil_module_t *module)
{
    if (!module || module->ctx != ctx) return ANVIL_CONST_DAG_INVALID;
    return check_constant_dag_impl(value, ctx, module);
}

bool anvil_value_is_constant_dag(const anvil_value_t *value,
                                 anvil_ctx_t *ctx)
{
    return anvil_value_check_constant_dag(value, ctx) ==
           ANVIL_CONST_DAG_VALID;
}

/* Whether an aggregate holds a decimal, whose zero is not zero bytes (an empty array holds no bytes). */
static bool type_holds_decimal(const anvil_type_t *type)
{
    if (type->kind == ANVIL_TYPE_DECIMAL)
        return true;
    if (type->kind == ANVIL_TYPE_ARRAY)
        return type->data.array.count > 0 && type_holds_decimal(type->data.array.elem);
    if (type->kind == ANVIL_TYPE_STRUCT)
        for (size_t i = 0; i < type->data.struc.num_fields; i++)
            if (type_holds_decimal(type->data.struc.fields[i]))
                return true;
    return false;
}

/* The zero of an aggregate that holds a decimal: each element's or member's own zero (a union's first member's). */
static anvil_value_t *aggregate_zero(anvil_ctx_t *ctx, anvil_type_t *type)
{
    if (type->kind == ANVIL_TYPE_ARRAY) {
        size_t count = type->data.array.count;
        anvil_value_t *element = anvil_const_zero(ctx, type->data.array.elem);
        anvil_value_t **elements = count ? malloc(count * sizeof *elements) : NULL;
        if (!element || (count && !elements)) {
            free(elements);
            return NULL;
        }
        for (size_t i = 0; i < count; i++)
            elements[i] = element;
        anvil_value_t *zero = anvil_const_array(ctx, type->data.array.elem, elements, count);
        free(elements);
        return zero;
    }
    if (type->data.struc.is_union) {
        anvil_value_t *member = anvil_const_zero(ctx, type->data.struc.fields[0]);
        return member ? anvil_const_union(ctx, type, 0, member) : NULL;
    }
    size_t count = type->data.struc.num_fields;
    anvil_value_t **fields = malloc(count * sizeof *fields);
    bool ok = fields != NULL;
    for (size_t i = 0; ok && i < count; i++)
        ok = (fields[i] = anvil_const_zero(ctx, type->data.struc.fields[i])) != NULL;
    anvil_value_t *zero = ok ? anvil_const_struct(ctx, type, fields, count) : NULL;
    free(fields);
    return zero;
}

anvil_value_t *anvil_const_zero(anvil_ctx_t *ctx, anvil_type_t *type)
{
    if (!ctx)
        return NULL;
    if (!type || type->owner_ctx != ctx || !anvil_sem_type_is_sized(type) || type->kind == ANVIL_TYPE_VOID || type->kind == ANVIL_TYPE_FUNC) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "A zero constant needs a sized type from its context");
        return NULL;
    }
    if (type->kind == ANVIL_TYPE_PTR)
        return anvil_const_null(ctx, type);
    if (type->kind == ANVIL_TYPE_DECIMAL)
        return anvil_const_decimal(ctx, type, "0");
    if ((type->kind == ANVIL_TYPE_ARRAY || type->kind == ANVIL_TYPE_STRUCT) && type_holds_decimal(type))
        return aggregate_zero(ctx, type);
    anvil_val_kind_t kind = anvil_type_is_integer(type)    ? ANVIL_VAL_CONST_INT
                            : anvil_type_is_floating(type) ? ANVIL_VAL_CONST_FLOAT
                            : type->kind == ANVIL_TYPE_ARRAY || type->kind == ANVIL_TYPE_STRUCT ? ANVIL_VAL_CONST_ZERO
                                                                                               : ANVIL_VAL_BLOCK;
    if (kind == ANVIL_VAL_BLOCK) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "No zero constant of this type");
        return NULL;
    }
    anvil_value_t *v = anvil_value_create(ctx, kind, type, NULL);
    if (v && kind == ANVIL_VAL_CONST_INT)
        v->data.i = 0;
    else if (v && kind == ANVIL_VAL_CONST_FLOAT)
        v->data.f = 0.0;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_decimal(anvil_ctx_t *ctx, anvil_type_t *type,
                                    const char *digits)
{
    if (!ctx) return NULL;
    if (!type || type->owner_ctx != ctx || type->kind != ANVIL_TYPE_DECIMAL) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                        "Decimal constant requires a decimal type from its context");
        return NULL;
    }
    if (!decimal_literal_is_valid(digits, type->data.decimal.precision,
                                  type->data.decimal.scale) ||
        (!type->data.decimal.is_signed && digits[0] == '-')) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Invalid decimal literal for the requested precision and scale");
        return NULL;
    }

    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_DECIMAL,
                                          type, NULL);
    if (!v) return NULL;
    v->data.decimal = anvil_ctx_strdup(ctx, digits);
    if (!v->data.decimal) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                        "Out of memory copying decimal constant");
        value_clear_payload(v);
        return NULL;
    }
    return constant_register(ctx, v);
}

const char *anvil_const_decimal_digits(anvil_value_t *value)
{
    if (!value || value->kind != ANVIL_VAL_CONST_DECIMAL) return NULL;
    return value->data.decimal;
}

anvil_value_t *anvil_const_null(anvil_ctx_t *ctx, anvil_type_t *ptr_type)
{
    if (!ctx || !ptr_type || ptr_type->owner_ctx != ctx ||
        ptr_type->kind != ANVIL_TYPE_PTR) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_NULL, ptr_type, NULL);
    if (v) v->data.u = 0;
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_string(anvil_ctx_t *ctx, const char *str)
{
    return ctx ? anvil_const_string_of(ctx, ctx->type_i8, str) : NULL;
}

anvil_value_t *anvil_const_string_of(anvil_ctx_t *ctx, anvil_type_t *byte_type, const char *str)
{
    if (!ctx || !str || !byte_type || byte_type->owner_ctx != ctx || (byte_type->kind != ANVIL_TYPE_I8 && byte_type->kind != ANVIL_TYPE_U8)) {
        if (ctx)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "a string constant's bytes are i8 or u8");
        return NULL;
    }
    anvil_type_t *type = anvil_type_ptr(ctx, byte_type);
    if (!type) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_STRING, type, NULL);
    if (!v) return NULL;
    v->data.str = anvil_ctx_strdup(ctx, str);
    if (!v->data.str) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                        "Out of memory copying string constant");
        value_clear_payload(v);
        return NULL;
    }
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_array(anvil_ctx_t *ctx, anvil_type_t *elem_type,
                                  anvil_value_t **elements, size_t num_elements)
{
    if (!ctx || !elem_type || elem_type->owner_ctx != ctx ||
        (num_elements > 0 && !elements) ||
        num_elements > SIZE_MAX / sizeof(anvil_value_t *)) {
        return NULL;
    }
    for (size_t i = 0; i < num_elements; i++) {
        if (!elements[i] || elements[i]->owner_ctx != ctx ||
            !value_is_constant(elements[i]) ||
            !anvil_types_equal(elements[i]->type, elem_type)) {
            return NULL;
        }
    }

    anvil_module_t *owner_module = NULL;
    for (size_t i = 0; i < num_elements; i++) {
        if (!elements[i]->owner_module) continue;
        if (owner_module && owner_module != elements[i]->owner_module) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Array constant mixes relocations from different modules");
            return NULL;
        }
        owner_module = elements[i]->owner_module;
    }
    
    anvil_type_t *arr_type = anvil_type_array(ctx, elem_type, num_elements);
    if (!arr_type) return NULL;
    anvil_value_t *v = anvil_value_create(ctx, ANVIL_VAL_CONST_ARRAY, arr_type, NULL);
    if (!v) return NULL;
    
    if (num_elements > 0) {
        v->data.aggregate.elements =
            anvil_ctx_malloc(ctx, num_elements * sizeof(anvil_value_t *));
        if (!v->data.aggregate.elements) {
            anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                            "Out of memory creating array constant");
            value_discard_new(ctx, v);
            return NULL;
        }
        memcpy(v->data.aggregate.elements, elements,
               num_elements * sizeof(anvil_value_t *));
    } else {
        v->data.aggregate.elements = NULL;
    }
    v->data.aggregate.num_elements = num_elements;
    v->owner_module = owner_module;

    anvil_const_dag_status_t dag = anvil_value_check_constant_dag(v, ctx);
    if (dag != ANVIL_CONST_DAG_VALID) {
        if (dag == ANVIL_CONST_DAG_INVALID)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Array constant is not a well-typed acyclic constant DAG");
        value_discard_new(ctx, v);
        return NULL;
    }
    return constant_register(ctx, v);
}

anvil_value_t *anvil_const_struct(anvil_ctx_t *ctx,
                                   anvil_type_t *struct_type,
                                   anvil_value_t **fields,
                                   size_t num_fields)
{
    if (!ctx || !struct_type || struct_type->owner_ctx != ctx ||
        struct_type->kind != ANVIL_TYPE_STRUCT ||
        !struct_type->data.struc.complete || struct_type->data.struc.is_union ||
        num_fields != struct_type->data.struc.num_fields ||
        (num_fields > 0 && !fields) ||
        num_fields > SIZE_MAX / sizeof(*fields)) {
        if (ctx) anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                                 "Struct constant requires the complete exact struct type");
        return NULL;
    }

    anvil_module_t *owner_module = NULL;
    for (size_t i = 0; i < num_fields; i++) {
        if (!fields[i] || fields[i]->owner_ctx != ctx ||
            !value_is_constant(fields[i]) ||
            !anvil_types_equal(fields[i]->type,
                               struct_type->data.struc.fields[i])) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "Struct constant field type does not match its declaration");
            return NULL;
        }
        if (fields[i]->owner_module) {
            if (owner_module && owner_module != fields[i]->owner_module) {
                anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                "Struct constant mixes relocations from different modules");
                return NULL;
            }
            owner_module = fields[i]->owner_module;
        }
    }

    anvil_value_t *value = anvil_value_create(
        ctx, ANVIL_VAL_CONST_STRUCT, struct_type, NULL);
    if (!value) return NULL;
    if (num_fields > 0) {
        value->data.aggregate.elements = anvil_ctx_malloc(
            ctx, num_fields * sizeof(*value->data.aggregate.elements));
        if (!value->data.aggregate.elements) {
            anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                            "Out of memory creating struct constant");
            value_discard_new(ctx, value);
            return NULL;
        }
        memcpy(value->data.aggregate.elements, fields,
               num_fields * sizeof(*fields));
    }
    value->data.aggregate.num_elements = num_fields;
    value->owner_module = owner_module;

    anvil_const_dag_status_t dag = anvil_value_check_constant_dag(value, ctx);
    if (dag != ANVIL_CONST_DAG_VALID) {
        if (dag == ANVIL_CONST_DAG_INVALID)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Struct constant is not a well-typed acyclic constant DAG");
        value_discard_new(ctx, value);
        return NULL;
    }
    return constant_register(ctx, value);
}

anvil_value_t *anvil_const_union(anvil_ctx_t *ctx, anvil_type_t *union_type,
                                 size_t member, anvil_value_t *value)
{
    if (!ctx || !anvil_type_is_union(union_type) || union_type->owner_ctx != ctx ||
        !union_type->data.struc.complete ||
        member >= union_type->data.struc.num_fields || !value ||
        value->owner_ctx != ctx || !value_is_constant(value) ||
        !anvil_types_equal(value->type, union_type->data.struc.fields[member])) {
        if (ctx) anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                                 "Union constant requires a complete union and a constant of the chosen member's type");
        return NULL;
    }
    anvil_value_t *result = anvil_value_create(ctx, ANVIL_VAL_CONST_STRUCT,
                                               union_type, NULL);
    if (!result) return NULL;
    result->data.aggregate.elements = anvil_ctx_malloc(ctx, sizeof(anvil_value_t *));
    if (!result->data.aggregate.elements) {
        value_discard_new(ctx, result);
        return NULL;
    }
    result->data.aggregate.elements[0] = value;
    result->data.aggregate.num_elements = 1;
    result->data.aggregate.union_member = member;
    result->owner_module = value->owner_module;
    anvil_const_dag_status_t dag = anvil_value_check_constant_dag(result, ctx);
    if (dag != ANVIL_CONST_DAG_VALID) {
        if (dag == ANVIL_CONST_DAG_INVALID)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Union constant is not a well-typed acyclic constant DAG");
        value_discard_new(ctx, result);
        return NULL;
    }
    return constant_register(ctx, result);
}

anvil_value_t *anvil_const_symbol_addr(anvil_value_t *symbol)
{
    if (!symbol || !symbol->owner_ctx || !symbol->owner_module ||
        (symbol->kind != ANVIL_VAL_GLOBAL &&
         symbol->kind != ANVIL_VAL_FUNC)) {
        if (symbol && symbol->owner_ctx)
            anvil_set_error(symbol->owner_ctx, ANVIL_ERR_INVALID_ARG,
                            "Relocatable address requires a live module symbol");
        return NULL;
    }
    anvil_ctx_t *ctx = symbol->owner_ctx;
    anvil_type_t *source_type;
    anvil_type_t *pointer_type;
    if (symbol->kind == ANVIL_VAL_FUNC) {
        if (!symbol->type || symbol->type->kind != ANVIL_TYPE_PTR ||
            !symbol->type->data.pointee ||
            symbol->type->data.pointee->kind != ANVIL_TYPE_FUNC) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "Function symbol has no callable pointer type");
            return NULL;
        }
        pointer_type = symbol->type;
        source_type = symbol->type->data.pointee;
    } else {
        source_type = symbol->type;
        pointer_type = anvil_type_ptr(ctx, source_type);
        if (!pointer_type) return NULL;
    }

    anvil_value_t *value = anvil_value_create(
        ctx, ANVIL_VAL_CONST_SYMBOL_ADDR, pointer_type, NULL);
    if (!value) return NULL;
    value->owner_module = symbol->owner_module;
    value->data.reloc.symbol = symbol;
    value->data.reloc.source_type = source_type;
    anvil_const_dag_status_t dag = anvil_value_check_constant_dag_for_module(
        value, ctx, symbol->owner_module);
    if (dag != ANVIL_CONST_DAG_VALID) {
        if (dag == ANVIL_CONST_DAG_INVALID)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Malformed relocatable symbol address");
        value_discard_new(ctx, value);
        return NULL;
    }
    return constant_register(ctx, value);
}

static bool reloc_addend_fits_target(const anvil_ctx_t *ctx, int64_t addend)
{
    const anvil_arch_info_t *info = ctx ? anvil_arch_get_info(ctx->arch) : NULL;
    unsigned bits = info ? (unsigned)info->addr_bits : 0;
    if (bits == 0 || bits > 64) return false;
    int64_t min, max;
    anvil_opt_int_limits(bits, false, &min, &max);
    return addend >= min && addend <= max;
}

anvil_value_t *anvil_const_gep(anvil_value_t *base,
                                anvil_type_t *source_type,
                                anvil_value_t **indices,
                                size_t num_indices)
{
    if (!base) return NULL;
    anvil_ctx_t *ctx = base->owner_ctx;
    if (!ctx || !base->owner_module ||
        (base->kind != ANVIL_VAL_CONST_SYMBOL_ADDR &&
         base->kind != ANVIL_VAL_CONST_GEP)) {
        if (ctx) anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                 "Constant GEP requires a live relocatable base");
        return NULL;
    }
    if (!source_type || source_type->owner_ctx != ctx ||
        !base->type || base->type->kind != ANVIL_TYPE_PTR ||
        !anvil_types_equal(base->type->data.pointee, source_type) ||
        !anvil_sem_type_is_sized(source_type) ||
        num_indices == 0 || !indices ||
        num_indices > SIZE_MAX / sizeof(*indices)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                        "Constant GEP source type does not match its base pointer");
        return NULL;
    }

    anvil_type_t *current = source_type;
    int64_t addend = base->data.reloc.addend;
    for (size_t i = 0; i < num_indices; i++) {
        anvil_gep_step_t step;
        int64_t step_offset;
        if (!indices[i] || indices[i]->owner_ctx != ctx ||
            indices[i]->owner_module ||
            indices[i]->kind != ANVIL_VAL_CONST_INT ||
            !anvil_gep_analyze_step(&current, indices[i], i, &step) ||
            !anvil_gep_const_step_offset(&step, indices[i], &step_offset) ||
            !anvil_gep_accumulate_offset(&addend, step_offset)) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Constant GEP requires valid constant integer indices and a representable addend");
            return NULL;
        }
    }
    if (!reloc_addend_fits_target(ctx, addend)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Constant GEP addend does not fit the target address width");
        return NULL;
    }

    anvil_value_t **saved_indices = NULL;
    if (num_indices > 0) {
        saved_indices = anvil_ctx_malloc(ctx,
                                         num_indices * sizeof(*saved_indices));
        if (!saved_indices) return NULL;
        memcpy(saved_indices, indices, num_indices * sizeof(*saved_indices));
    }
    anvil_type_t *result_type = anvil_type_ptr(ctx, current);
    if (!result_type) { free(saved_indices); return NULL; }
    anvil_value_t *value = anvil_value_create(
        ctx, ANVIL_VAL_CONST_GEP, result_type, NULL);
    if (!value) { free(saved_indices); return NULL; }
    value->owner_module = base->owner_module;
    value->data.reloc.symbol = base->data.reloc.symbol;
    value->data.reloc.base = base;
    value->data.reloc.source_type = source_type;
    value->data.reloc.indices = saved_indices;
    value->data.reloc.num_indices = num_indices;
    value->data.reloc.addend = addend;
    anvil_const_dag_status_t dag = anvil_value_check_constant_dag_for_module(
        value, ctx, base->owner_module);
    if (dag != ANVIL_CONST_DAG_VALID) {
        if (dag == ANVIL_CONST_DAG_INVALID)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Malformed typed constant GEP");
        value_discard_new(ctx, value);
        return NULL;
    }
    return constant_register(ctx, value);
}

anvil_value_t *anvil_const_ptr_cast(anvil_value_t *base, anvil_type_t *ptr_type)
{
    if (!base) return NULL;
    anvil_ctx_t *ctx = base->owner_ctx;
    if (!ctx || !base->owner_module ||
        (base->kind != ANVIL_VAL_CONST_SYMBOL_ADDR &&
         base->kind != ANVIL_VAL_CONST_GEP) ||
        !base->type || base->type->kind != ANVIL_TYPE_PTR ||
        !ptr_type || ptr_type->owner_ctx != ctx ||
        ptr_type->kind != ANVIL_TYPE_PTR) {
        if (ctx) anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                 "Constant pointer cast requires a live relocatable base and a pointer type");
        return NULL;
    }
    if (anvil_types_equal(base->type, ptr_type)) return base;

    anvil_value_t *value = anvil_value_create(ctx, ANVIL_VAL_CONST_GEP,
                                              ptr_type, NULL);
    if (!value) return NULL;
    value->owner_module = base->owner_module;
    value->data.reloc.symbol = base->data.reloc.symbol;
    value->data.reloc.base = base;
    value->data.reloc.source_type = base->type->data.pointee;
    value->data.reloc.indices = NULL;
    value->data.reloc.num_indices = 0;
    value->data.reloc.addend = base->data.reloc.addend;
    anvil_const_dag_status_t dag = anvil_value_check_constant_dag_for_module(
        value, ctx, base->owner_module);
    if (dag != ANVIL_CONST_DAG_VALID) {
        if (dag == ANVIL_CONST_DAG_INVALID)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Malformed constant pointer cast");
        value_discard_new(ctx, value);
        return NULL;
    }
    return constant_register(ctx, value);
}

bool anvil_global_set_initializer(anvil_value_t *global, anvil_value_t *init)
{
    if (!global) return false;
    if (global->kind != ANVIL_VAL_GLOBAL || !global->owner_ctx ||
        !global->owner_module) {
        if (global->owner_ctx)
            anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_ARG,
                            "Initializer target is not a live global symbol");
        return false;
    }
    if (!init) {
        global->data.global.init = NULL;
        return true;
    }
    if (global->data.global.is_declaration) {
        if (global->owner_ctx)
            anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_OP,
                            "A global declaration cannot have an initializer; define it first");
        return false;
    }
    if (!global->owner_ctx || init->owner_ctx != global->owner_ctx ||
        !anvil_types_equal(global->type, init->type)) {
        if (global->owner_ctx) {
            anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_ARG,
                            "Global initializer must be a same-context constant DAG of the global type");
        }
        return false;
    }
    if (!anvil_global_initializer_valid(global->owner_module, global->type, init))
        return false;
    anvil_global_install_initializer(global, init);
    return true;
}

bool anvil_global_initializer_valid(const anvil_module_t *module, const anvil_type_t *type, const anvil_value_t *init)
{
    anvil_ctx_t *ctx = module ? module->ctx : NULL;
    if (!ctx || !init || init->owner_ctx != ctx || !anvil_types_equal((anvil_type_t *)type, init->type)) {
        if (ctx)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "Global initializer must be a same-context constant DAG of the global type");
        return false;
    }
    anvil_const_dag_status_t dag = anvil_value_check_constant_dag_for_module(init, ctx, module);
    if (dag != ANVIL_CONST_DAG_VALID) {
        if (dag == ANVIL_CONST_DAG_INVALID)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "Global initializer must be a well-typed acyclic constant DAG");
        return false;
    }
    return true;
}

void anvil_global_install_initializer(anvil_value_t *global, anvil_value_t *init)
{
    global->data.global.init = init;
}

anvil_type_t *anvil_value_get_type(anvil_value_t *val)
{
    return val ? val->type : NULL;
}

bool anvil_value_is_bool(anvil_value_t *val)
{
    return val && anvil_type_is_bool(val->type);
}

bool anvil_value_is_const_int(anvil_value_t *val)
{
    return val && val->kind == ANVIL_VAL_CONST_INT;
}

bool anvil_value_is_const_float(anvil_value_t *val)
{
    return val && val->kind == ANVIL_VAL_CONST_FLOAT;
}

int64_t anvil_const_int_signed_value(anvil_value_t *val)
{
    if (!anvil_value_is_const_int(val)) return 0;
    return val->type && !val->type->is_signed ? (int64_t)val->data.u
                                              : val->data.i;
}

uint64_t anvil_const_int_unsigned_value(anvil_value_t *val)
{
    if (!anvil_value_is_const_int(val)) return 0;
    return val->type && !val->type->is_signed ? val->data.u
                                              : (uint64_t)val->data.i;
}

double anvil_const_float_value(anvil_value_t *val)
{
    if (!anvil_value_is_const_float(val)) return 0.0;
    return val->data.f;
}

bool anvil_global_set_constant(anvil_value_t *global, bool constant)
{
    if (!global || global->kind != ANVIL_VAL_GLOBAL || !global->owner_module) {
        if (global && global->owner_ctx)
            anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_ARG, "Only a live global can be marked constant");
        return false;
    }
    if (constant && global->data.global.is_declaration) {
        anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_OP, "A global declaration cannot be marked constant; define it first");
        return false;
    }
    global->data.global.is_constant = constant;
    return true;
}

bool anvil_global_is_constant(const anvil_value_t *global)
{
    return global && global->kind == ANVIL_VAL_GLOBAL && global->data.global.is_constant;
}

bool anvil_global_set_alignment(anvil_value_t *global, size_t align)
{
    if (!global || global->kind != ANVIL_VAL_GLOBAL || !global->owner_module || !global->type) {
        if (global && global->owner_ctx)
            anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_ARG, "Only a live global takes an alignment");
        return false;
    }
    if (!anvil_alignment_fits(align, global->type)) {
        anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_ARG, "A global's alignment must be a power of two at least its type's");
        return false;
    }
    global->data.global.align = align;
    return true;
}

size_t anvil_global_alignment(const anvil_value_t *global)
{
    if (!global || global->kind != ANVIL_VAL_GLOBAL || !global->type)
        return 0;
    return anvil_object_alignment(global->type, global->data.global.align);
}

static bool no_wrap_operation(const anvil_instr_t *instr)
{
    if (instr->op != ANVIL_OP_ADD && instr->op != ANVIL_OP_SUB && instr->op != ANVIL_OP_MUL && instr->op != ANVIL_OP_NEG && instr->op != ANVIL_OP_TRUNC &&
        instr->op != ANVIL_OP_SDIV && instr->op != ANVIL_OP_UDIV && instr->op != ANVIL_OP_ABS)
        return false;
    anvil_type_t *type = instr->result ? instr->result->type : NULL;
    if (type && type->kind == ANVIL_TYPE_VECTOR)
        type = type->data.vector.element;
    return type && anvil_type_is_integer(type);
}

bool anvil_set_no_wrap(anvil_value_t *value, bool no_wrap)
{
    if (!value || value->kind != ANVIL_VAL_INSTR || !value->data.instr || !no_wrap_operation(value->data.instr))
        return false;
    value->data.instr->no_wrap = no_wrap;
    return true;
}

bool anvil_is_no_wrap(const anvil_value_t *value)
{
    return value && value->kind == ANVIL_VAL_INSTR && value->data.instr && value->data.instr->no_wrap;
}

bool anvil_instr_no_wrap_valid(const anvil_instr_t *instr)
{
    return !instr->no_wrap || no_wrap_operation(instr);
}

size_t anvil_terminator_successor_count(const anvil_instr_t *terminator)
{
    if (!terminator)
        return 0;
    if (terminator->op == ANVIL_OP_BR)
        return 1;
    if (terminator->op == ANVIL_OP_BR_COND)
        return 2;
    if (terminator->op == ANVIL_OP_SWITCH)
        return 1 + terminator->num_switch_cases;
    return 0;
}

bool anvil_branch_weighable(const anvil_instr_t *terminator)
{
    return terminator && (terminator->op == ANVIL_OP_BR_COND || terminator->op == ANVIL_OP_SWITCH);
}

const uint32_t *anvil_branch_weights(const anvil_instr_t *terminator)
{
    if (!anvil_branch_weighable(terminator) || !terminator->branch_weights ||
        terminator->branch_weight_count != anvil_terminator_successor_count(terminator))
        return NULL;
    return terminator->branch_weights;
}

bool anvil_branch_set_weights(anvil_ctx_t *ctx, anvil_instr_t *terminator, const uint32_t *weights, size_t count)
{
    uint32_t *copy = count ? anvil_ctx_calloc(ctx, count, sizeof(*copy)) : NULL;
    if (!copy)
        return false;
    memcpy(copy, weights, count * sizeof(*copy));
    free(terminator->branch_weights);
    terminator->branch_weights = copy;
    terminator->branch_weight_count = count;
    return true;
}

void anvil_branch_drop_weights(anvil_instr_t *terminator)
{
    free(terminator->branch_weights);
    terminator->branch_weights = NULL;
    terminator->branch_weight_count = 0;
}

void anvil_branch_swap_targets(anvil_instr_t *branch)
{
    anvil_block_t *block = branch->true_block;
    branch->true_block = branch->false_block;
    branch->false_block = block;
    if (anvil_branch_weights(branch)) {
        uint32_t weight = branch->branch_weights[0];
        branch->branch_weights[0] = branch->branch_weights[1];
        branch->branch_weights[1] = weight;
    }
}

bool anvil_instr_copy_attributes(anvil_instr_t *copy, const anvil_instr_t *original)
{
    const uint32_t *weights = anvil_branch_weights(original);
    if (weights && !anvil_branch_set_weights(NULL, copy, weights, original->branch_weight_count))
        return false;
    copy->fcmp_pred = original->fcmp_pred;
    copy->lane_cast = original->lane_cast;
    copy->call_cc = original->call_cc;
    copy->memory_access = original->memory_access;
    copy->source_alignment = original->source_alignment;
    copy->atomic = original->atomic;
    copy->no_wrap = original->no_wrap;
    copy->aux_type = original->aux_type;
    copy->loc = original->loc;
    if (original->call_arg_attrs && original->num_operands > 1) {
        size_t count = original->num_operands - 1;
        copy->call_arg_attrs = malloc(count);
        if (!copy->call_arg_attrs)
            return false;
        memcpy(copy->call_arg_attrs, original->call_arg_attrs, count);
    }
    return true;
}

anvil_param_attr_t anvil_call_arg_attr(const anvil_instr_t *call, const anvil_type_t *fn_type, size_t index)
{
    if (fn_type && index < fn_type->data.func.num_params)
        return anvil_type_func_param_attr(fn_type, index);
    if (call && call->call_arg_attrs && index + 1 < call->num_operands)
        return (anvil_param_attr_t)call->call_arg_attrs[index];
    return ANVIL_PARAM_PLAIN;
}

bool anvil_call_args_plain(const anvil_instr_t *call)
{
    anvil_type_t *fn_type = call && call->op == ANVIL_OP_CALL && call->num_operands ? anvil_sem_callee_func_type(call->operands[0]) : NULL;
    if (!fn_type)
        return false;
    for (size_t i = 0; i + 1 < call->num_operands; i++)
        if (anvil_call_arg_attr(call, fn_type, i) != ANVIL_PARAM_PLAIN)
            return false;
    return true;
}
