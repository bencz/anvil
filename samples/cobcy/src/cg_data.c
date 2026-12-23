/* Storage and operands: the globals of the records, their addresses with
 * subscripts and reference modification, and the cob_field of every
 * operand the run-time library takes. */
#include "codegen.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static char *item_symbol(program *prog, const data_item *item)
{
    char *name = xprintf("cobol_%s_%s", prog->symbol, item->name ? item->name : "filler");
    for (char *p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_'))
            *p = '_';
    char *unique = xprintf("%s_%d", name, cg.unique++);
    free(name);
    return unique;
}

static int storage_size(const data_item *record)
{
    return record->storage_size > record->size ? record->storage_size : record->size;
}

static anvil_value_t *storage_global(program *prog, data_item *record, const unsigned char *image)
{
    char *name = item_symbol(prog, record);
    int size = storage_size(record);
    anvil_type_t *type = anvil_type_array(cg.ctx, cg.i8, size ? (size_t)size : 1);
    anvil_value_t *global = anvil_module_add_global(cg.module, name, type, ANVIL_LINK_INTERNAL);
    free(name);
    bool zero = true;
    for (int i = 0; image && i < record->size; i++)
        zero &= image[i] == 0;
    if (!image || zero)
        anvil_global_set_initializer(global, anvil_const_zero(cg.ctx, type));
    else {
        anvil_value_t **elements = xmalloc((size_t)size * sizeof *elements);
        for (int i = 0; i < size; i++)
            elements[i] = anvil_const_i8(cg.ctx, (int8_t)(i < record->size ? image[i] : 0));
        anvil_global_set_initializer(global, anvil_const_array(cg.ctx, cg.i8, elements, (size_t)size));
        free(elements);
    }
    anvil_global_set_alignment(global, 8);
    return global;
}

static void index_names_of(data_item *item, vec *out)
{
    for (size_t i = 0; i < item->index_names.count; i++)
        vec_push(out, VEC_AT(item->index_names, i));
    for (data_item *c = item->first_child; c; c = c->next_sibling)
        if (c->level != 88)
            index_names_of(c, out);
}

void data_program_storage(program *prog)
{
    data_item *rc = prog->return_code;
    rc->storage = storage_global(prog, rc, NULL);
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        if (record->level != 1)
            continue;
        vec indexes = { 0 };
        index_names_of(record, &indexes);
        for (size_t k = 0; k < indexes.count; k++) {
            data_item *index = VEC_AT(indexes, k);
            unsigned char one[INDEX_SIZE];
            target_integer(1, INDEX_SIZE, cg.big_endian, one);
            index->storage = storage_global(prog, index, one);
        }
        free(indexes.items);
        if (record->section != SECTION_WORKING)
            continue;
        if (record->redefines) {
            record->storage = record->redefines->storage;
            continue;
        }
        unsigned char *image = record_image(record, cg.ctx);
        record->storage = storage_global(prog, record, image);
        free(image);
    }
}

void cg_initial_image(data_item *record, anvil_value_t *storage)
{
    /* The whole storage: a larger REDEFINES extends it past the record, its tail zeros as in storage_global. */
    int size = storage_size(record);
    unsigned char *image = xcalloc((size_t)size + 1, 1);
    unsigned char *own = record_image(record, cg.ctx);
    memcpy(image, own, (size_t)record->size);
    free(own);
    anvil_value_t *initial = cg_bytes(image, (size_t)size, false);
    free(image);
    operand from = { 0 };
    from.attr = group_attr();
    from.data = cg_byte_pointer(initial);
    from.size = cg_i32(size);
    from.static_size = size;
    operand to = from;
    to.data = cg_byte_pointer(storage);
    anvil_value_t *args[] = { cg_field(&from), cg_field(&to) };
    rt_call(RT_MOVE, args, 2);
}

/* The storage the function itself provides: LINKAGE items are its
 * parameters, LOCAL-STORAGE an initialized stack area. */
void data_function_storage(program *prog)
{
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        if (record->level != 1)
            continue;
        if (record->section == SECTION_LINKAGE)
            record->storage = NULL;
        if (record->section == SECTION_LOCAL) {
            if (record->redefines) {
                record->storage = record->redefines->storage;
                continue;
            }
            record->storage = cg_alloca_bytes(storage_size(record), "local");
            cg_initial_image(record, record->storage);
        }
    }
    if (prog->returning && prog->returning->section == SECTION_LINKAGE)
        prog->returning->storage = cg_alloca_bytes(prog->returning->size, "returning");
    for (size_t i = 0; i < prog->using_params.count; i++) {
        using_param *u = VEC_AT(prog->using_params, i);
        if (!u->item)
            continue;
        anvil_value_t *param = anvil_func_get_param(cg.function, i);
        if (u->mode == CALL_BY_VALUE) {
            anvil_value_t *storage = cg_alloca_bytes(u->item->size, "by_value");
            u->item->storage = storage;
            if (u->item->category != CAT_NUMERIC) {
                /* A one-character item arrives as its byte (call_argument_value). */
                if (u->item->size != 1)
                    error_at(u->item->loc, "BY VALUE receives a numeric item or a one-character item");
                cg_store(anvil_build_trunc(cg.ctx, param, cg.i8, "byte"), storage);
                continue;
            }
            operand target = cg_item_operand(u->item);
            anvil_value_t *value = anvil_value_get_type(param) == cg.i64 ? param : anvil_build_sext(cg.ctx, param, cg.i64, "value");
            cg_store_integer(&target, value);
        } else
            u->item->storage = param;
    }
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        if (record->level == 1 && record->section == SECTION_LINKAGE && record->redefines)
            record->storage = record->redefines->storage;
    }
}

anvil_value_t *record_base(data_item *record)
{
    if (record->section == SECTION_FILE) {
        if (record->file && record->file->area)
            return cg_byte_pointer(record->file->area);
        return cg_null();
    }
    if (record->section == SECTION_LOCAL && record->program != cg.prog) {
        error_at(record->loc, "'%s' of a containing program's LOCAL-STORAGE is not addressable here", record->name ? record->name : "FILLER");
        return cg_null();
    }
    if (!record->storage)
        return cg_null();
    if (record->section == SECTION_LINKAGE && record->program != cg.prog) {
        error_at(record->loc, "a GLOBAL LINKAGE item of a containing program is not supported");
        return cg_null();
    }
    return cg_byte_pointer(record->storage);
}

static bool static_record(const data_item *record)
{
    return record->section == SECTION_WORKING || record->section == SECTION_FILE || record->section == SECTION_SPECIAL;
}

/* The chain of tables (OCCURS) from the outermost to the item. */
static int table_chain(data_item *item, data_item **chain)
{
    int count = 0;
    for (data_item *up = item; up; up = up->parent)
        if (up->occurs_max)
            count++;
    int at = count;
    for (data_item *up = item; up; up = up->parent)
        if (up->occurs_max)
            chain[--at] = up;
    return count;
}

/* An item's offset in its record's storage (a RENAMES item's too: its record is the one it renames). */
static int64_t offset_in_record(const data_item *item)
{
    const data_item *record = item->record ? item->record : item;
    return item->offset - record->offset;
}

anvil_value_t *cg_item_address(data_item *item, anvil_value_t **subscripts, size_t count)
{
    data_item *record = item->record ? item->record : item;
    anvil_value_t *base = record_base(record);
    int64_t offset = offset_in_record(item);
    data_item *chain[LEVELS_MAX];
    int dimensions = table_chain(item, chain);
    anvil_value_t *dynamic = NULL;
    for (int i = 0; i < dimensions && (size_t)i < count; i++) {
        anvil_value_t *index = anvil_build_sub(cg.ctx, subscripts[i], cg_i64(1), "index");
        anvil_value_t *step = anvil_build_mul(cg.ctx, index, cg_i64(chain[i]->size), "step");
        dynamic = dynamic ? anvil_build_add(cg.ctx, dynamic, step, "offset") : step;
    }
    anvil_value_t *address = cg_offset_const(base, offset);
    if (dynamic)
        address = cg_offset(address, dynamic);
    return address;
}

anvil_value_t *cg_index_value(data_item *index)
{
    anvil_value_t *value = cg_load(cg.i32, cg_byte_pointer(index->storage), "index");
    return anvil_build_sext(cg.ctx, value, cg.i64, "index");
}

void cg_index_store(data_item *index, anvil_value_t *value)
{
    if (anvil_value_get_type(value) != cg.i32)
        value = anvil_build_trunc(cg.ctx, value, cg.i32, "index");
    cg_store(value, cg_byte_pointer(index->storage));
}

/* The size of an item whose last part is a table of variable length
 * (OCCURS DEPENDING ON): up to the current number of occurrences. */
anvil_value_t *cg_item_size(data_item *item)
{
    data_item *odo = item->category == CAT_GROUP ? item_odo(item) : NULL;
    if (!odo || odo == item)
        return NULL;
    expr depending = { EXPR_OPERAND, odo->loc, NULL, NULL, NULL };
    ref r = { REF_ITEM, odo->loc, odo->depending, { 0 }, NULL, NULL, { 0 }, 0, { 0 } };
    depending.operand = &r;
    anvil_value_t *count = cg_integer(&depending);
    anvil_value_t *bytes = anvil_build_mul(cg.ctx, count, cg_i64(odo->size), "table");
    anvil_value_t *size = anvil_build_add(cg.ctx, bytes, cg_i64(odo->offset - item->offset), "size");
    return anvil_build_trunc(cg.ctx, size, cg.i32, "size");
}

static void item_attributes(operand *op, data_item *item)
{
    item_attr(item, &op->attr);
    op->numeric = item->category == CAT_NUMERIC || item->category == CAT_INDEX;
    op->is_float = item->usage == USAGE_FLOAT || item->usage == USAGE_DOUBLE;
}

operand cg_item_operand(data_item *item)
{
    operand op = { 0 };
    op.item = item;
    item_attributes(&op, item);
    if (item->is_index_name) {
        op.data = cg_byte_pointer(item->storage);
        op.size = cg_i32(item->size);
        op.static_size = item->size;
        return op;
    }
    data_item *record = item->record ? item->record : item;
    op.data = cg_item_address(item, NULL, 0);
    anvil_value_t *size = cg_item_size(item);
    op.static_size = size ? -1 : item->size;
    op.size = size ? size : cg_i32(item->size);
    if (!size && static_record(record) && item_dimensions(item) == 0)
        op.field = item->field;
    return op;
}

/* An item subordinate to a group operand: its storage at its offset in
 * the group's (subscripted) storage. */
operand cg_sub_operand(const operand *group, data_item *item)
{
    operand op = { 0 };
    op.item = item;
    item_attributes(&op, item);
    op.data = cg_offset_const(group->data, item->offset - group->item->offset);
    op.size = cg_i32(item->size);
    op.static_size = item->size;
    op.source = group->source;
    return op;
}

operand cg_literal_operand(const literal *lit)
{
    operand op = { 0 };
    op.lit = lit;
    unsigned char *data;
    int32_t size;
    literal_attr(lit, &op.attr, &data, &size);
    /* Text read as a number (NUMVAL, a MOVE to a numeric item) takes the
     * program's decimal point, as its items do. */
    if (cg.prog && cg.prog->decimal_comma)
        op.attr.flags |= COB_FLAG_DECIMAL_COMMA;
    op.data = cg_byte_pointer(cg_bytes(data, (size_t)size, false));
    literal_data_release(lit, data);
    op.size = cg_i32(size);
    op.static_size = size;
    op.numeric = lit->kind == LIT_NUMERIC || (lit->kind == LIT_FIGURATIVE && lit->figurative == FIG_ZERO);
    return op;
}

static bool has_all_subscript(const ref *r)
{
    for (size_t i = 0; r->kind == REF_ITEM && i < r->subscripts.count; i++)
        if (!VEC_AT(r->subscripts, i))
            return true;
    return false;
}

/* The fields of a table reference with ALL subscripts: every occurrence of
 * those dimensions, in order (the last dimension varying fastest). */
static void all_occurrences(const ref *r, vec *fields)
{
    data_item *chain[LEVELS_MAX];
    int dimensions = table_chain(r->item, chain);
    anvil_value_t *values[LEVELS_MAX];
    int counters[LEVELS_MAX];
    for (int d = 0; d < dimensions; d++) {
        expr *e = VEC_AT(r->subscripts, d);
        values[d] = e ? cg_integer(e) : NULL;
        counters[d] = 1;
        if (!e && chain[d]->depending)
            error_at(r->loc, "subscript ALL of a table of variable length is not supported");
    }
    for (;;) {
        anvil_value_t *subscripts[LEVELS_MAX];
        for (int d = 0; d < dimensions; d++)
            subscripts[d] = values[d] ? values[d] : cg_i64(counters[d]);
        operand op = { 0 };
        op.item = r->item;
        item_attributes(&op, r->item);
        op.data = cg_item_address(r->item, subscripts, (size_t)dimensions);
        op.size = cg_i32(r->item->size);
        op.static_size = r->item->size;
        op.source = r;
        vec_push(fields, cg_field(&op));
        int d = dimensions - 1;
        while (d >= 0 && (values[d] || counters[d] == chain[d]->occurs_max)) {
            if (!values[d])
                counters[d] = 1;
            d--;
        }
        if (d < 0)
            return;
        counters[d]++;
    }
}

static anvil_value_t *function_call(const ref *r, operand *op)
{
    const function_info *info = function_by_code(r->function);
    bool alphanumeric_args = false;
    vec fields = { 0 };
    for (size_t i = 0; i < r->arguments.count; i++) {
        const expr *e = VEC_AT(r->arguments, i);
        anvil_value_t *field;
        if (e->kind == EXPR_OPERAND && has_all_subscript(e->operand)) {
            all_occurrences(e->operand, &fields);
            alphanumeric_args |= !ref_is_numeric(e->operand);
            continue;
        }
        if (e->kind == EXPR_OPERAND) {
            operand arg = cg_operand(e->operand);
            field = cg_field(&arg);
            alphanumeric_args |= !arg.numeric;
        } else
            field = cg_decimal_field(cg_decimal_of(e));
        vec_push(&fields, field);
    }
    size_t count = fields.count;
    anvil_value_t *array = cg_alloca(anvil_type_array(cg.ctx, cg.ptr, count ? count : 1), "arguments");
    for (size_t i = 0; i < count; i++) {
        anvil_value_t *indices[] = { cg_i32(0), cg_i32((int32_t)i) };
        anvil_value_t *slot = anvil_build_gep(cg.ctx, anvil_type_array(cg.ctx, cg.ptr, count), array, indices, 2, "argument");
        cg_store(cg_byte_pointer(VEC_AT(fields, i)), slot);
    }
    free(fields.items);
    if (r->function == COB_FN_WHEN_COMPILED) {
        /* One stamp for the compilation, the literal every WHEN-COMPILED reads. */
        static char stamp[COB_DATE_TIME_SIZE + 1];
        static literal compiled = { 0 };
        if (!stamp[0]) {
            /* In UTC, which the offset +0000 states. */
            if (cobcy_options.compile_time)
                snprintf(stamp, sizeof stamp, "%s00+0000", cobcy_options.compile_time);
            else {
                time_t now = time(NULL);
                struct tm *utc = now == (time_t)-1 ? NULL : gmtime(&now);
                if (!utc || !strftime(stamp, sizeof stamp, "%Y%m%d%H%M%S00+0000", utc)) {
                    error_at(r->loc, "cannot read the time WHEN-COMPILED returns: give it with -compile-time=");
                    stamp[0] = '\0';
                }
            }
            compiled.kind = LIT_ALPHANUMERIC;
            compiled.bytes = stamp;
            compiled.length = strlen(stamp);
        }
        operand arg = cg_literal_operand(&compiled);
        anvil_value_t *indices[] = { cg_i32(0), cg_i32(0) };
        anvil_value_t *slot = anvil_build_gep(cg.ctx, anvil_type_array(cg.ctx, cg.ptr, 1), array, indices, 2, "argument");
        cg_store(cg_byte_pointer(cg_field(&arg)), slot);
        count = 1;
    }
    anvil_value_t *args[] = { cg_i32(r->function), cg_i32((int32_t)count), cg_byte_pointer(array) };
    op->numeric = info->result == FUNCTION_NUMERIC || (info->result == FUNCTION_AS_ARGUMENTS && !alphanumeric_args);
    op->attr.type = op->numeric ? COB_TYPE_NUMERIC_DECIMAL : COB_TYPE_ALPHANUMERIC;
    op->attr.digits = COB_DIGITS_MAX;
    op->static_size = -1;
    if (++cg.function_results_used > cg.function_results_max)
        cg.function_results_max = cg.function_results_used;
    return rt_call(RT_FUNCTION, args, 3);
}

static bool is_integer_literal(const expr *e)
{
    return e && e->kind == EXPR_OPERAND && e->operand->kind == REF_LITERAL && e->operand->lit.kind == LIT_NUMERIC;
}

static void apply_refmod(operand *op, const ref *r)
{
    /* Literal bounds give the size at compile time (BY CONTENT copies it). */
    int static_size = -1;
    if (is_integer_literal(r->refmod_length))
        static_size = (int)literal_integer(&r->refmod_length->operand->lit);
    else if (!r->refmod_length && is_integer_literal(r->refmod_start) && op->static_size >= 0)
        static_size = op->static_size - (int)literal_integer(&r->refmod_start->operand->lit) + 1;
    anvil_value_t *start = cg_integer(r->refmod_start);
    anvil_value_t *skip = anvil_build_sub(cg.ctx, start, cg_i64(1), "skip");
    if (!op->data) {
        anvil_value_t *field = anvil_build_bitcast(cg.ctx, op->field, anvil_type_ptr(cg.ctx, cg.field_type), "function_field");
        anvil_value_t *data_slot = anvil_build_struct_gep(cg.ctx, cg.field_type, field, 0, "data");
        anvil_value_t *size_slot = anvil_build_struct_gep(cg.ctx, cg.field_type, field, 2, "size");
        op->data = cg_load(cg.ptr, data_slot, "data");
        op->size = cg_load(cg.i32, size_slot, "size");
    }
    op->data = cg_offset(op->data, skip);
    if (r->refmod_length) {
        anvil_value_t *length = cg_integer(r->refmod_length);
        op->size = anvil_build_trunc(cg.ctx, length, cg.i32, "length");
    } else {
        anvil_value_t *rest = anvil_build_sub(cg.ctx, anvil_build_sext(cg.ctx, op->size, cg.i64, "size"), skip, "rest");
        op->size = anvil_build_trunc(cg.ctx, rest, cg.i32, "length");
    }
    op->static_size = static_size > 0 ? static_size : -1;
    op->field = NULL;
    memset(&op->attr, 0, sizeof op->attr);
    op->attr.type = COB_TYPE_ALPHANUMERIC;
    op->attr.currency = '$';
    op->numeric = false;
    op->is_float = false;
    op->attr_value = NULL;
}

operand cg_operand(const ref *r)
{
    operand op = { 0 };
    op.source = r;
    switch (r->kind) {
    case REF_LITERAL:
        op = cg_literal_operand(&r->lit);
        op.source = r;
        return op;
    case REF_FUNCTION:
        op.field = function_call(r, &op);
        if (r->refmod_start)
            apply_refmod(&op, r);
        return op;
    case REF_LENGTH_OF:
    case REF_ADDRESS_OF: {
        operand inner = cg_operand(&(ref){ REF_ITEM, r->loc, r->item, r->subscripts, r->refmod_start, r->refmod_length, { 0 }, 0, { 0 } });
        /* Room for an i64 (LENGTH OF, a COMP-5 item) or a pointer. */
        anvil_value_t *slot = cg_alloca_bytes(sizeof(int64_t), r->kind == REF_LENGTH_OF ? "length" : "address");
        if (r->kind == REF_LENGTH_OF) {
            anvil_value_t *size = anvil_build_sext(cg.ctx, inner.size, cg.i64, "length");
            cg_store(size, slot);
            op.attr.type = COB_TYPE_NUMERIC_COMP5;
            op.attr.digits = COB_DIGITS_MAX;
            op.attr.flags = COB_FLAG_SIGNED;
            op.numeric = true;
            op.size = cg_i32((int32_t)sizeof(int64_t));
            op.static_size = (int)sizeof(int64_t);
        } else {
            cg_store(inner.data, slot);
            op.attr.type = COB_TYPE_POINTER;
            op.size = cg_i32(cg.pointer_size);
            op.static_size = cg.pointer_size;
        }
        op.attr.currency = '$';
        op.data = slot;
        return op;
    }
    case REF_ITEM:
        break;
    }
    data_item *item = r->item;
    if (!item || item->level == 88) {
        error_at(r->loc, "a condition name is not a data item");
        /* The operand points at its literal, which outlives this call. */
        static literal space;
        space = (literal){ LIT_FIGURATIVE, false, FIG_SPACE, " ", 1, false, 0, 0, " ", r->loc };
        return cg_literal_operand(&space);
    }
    if (!r->subscripts.count) {
        op = cg_item_operand(item);
    } else {
        anvil_value_t *subscripts[LEVELS_MAX];
        size_t count = r->subscripts.count < LEVELS_MAX ? r->subscripts.count : LEVELS_MAX;
        for (size_t i = 0; i < count; i++)
            subscripts[i] = cg_integer(VEC_AT(r->subscripts, i));
        item_attributes(&op, item);
        op.item = item;
        op.data = cg_item_address(item, subscripts, count);
        anvil_value_t *size = cg_item_size(item);
        op.size = size ? size : cg_i32(item->size);
        op.static_size = size ? -1 : item->size;
    }
    op.source = r;
    if (r->refmod_start)
        apply_refmod(&op, r);
    return op;
}

static bool operand_is_static(const operand *op)
{
    if (op->lit)
        return true;
    if (!op->item)
        return false;
    if (op->item->is_index_name)
        return true;
    if (op->source && (op->source->subscripts.count || op->source->refmod_start))
        return false;
    return op->static_size >= 0 && op->item->record && static_record(op->item->record) && item_dimensions(op->item) == 0;
}

typedef struct literal_field {
    anvil_value_t *data;
    anvil_value_t *attr;
    int size;
    anvil_value_t *field;
} literal_field;

static vec literal_fields;

static anvil_value_t *static_field(operand *op)
{
    anvil_value_t *data;
    if (op->lit) {
        for (size_t i = 0; i < literal_fields.count; i++) {
            literal_field *lf = VEC_AT(literal_fields, i);
            if (lf->data == op->data && lf->attr == op->attr_value && lf->size == op->static_size)
                return lf->field;
        }
        data = op->data;
    } else if (op->item->is_index_name)
        data = cg_byte_pointer(op->item->storage);
    else {
        data_item *record = op->item->record;
        anvil_value_t *base = record->section == SECTION_FILE ? record->file->area : record->storage;
        int64_t offset = offset_in_record(op->item);
        data = cg_byte_pointer(base);
        if (offset) {
            anvil_value_t *indices[] = { cg.pointer_size == 4 ? cg_i32((int32_t)offset) : cg_i64(offset) };
            data = anvil_const_gep(data, cg.i8, indices, 1);
        }
    }
    char *name = cg_symbol("field");
    anvil_value_t *global = anvil_module_add_global(cg.module, name, cg.field_type, ANVIL_LINK_INTERNAL);
    free(name);
    anvil_value_t *members[] = { data, cg_byte_pointer(op->attr_value), cg_i32(op->static_size) };
    anvil_global_set_initializer(global, anvil_const_struct(cg.ctx, cg.field_type, members, 3));
    anvil_global_set_constant(global, true);
    if (op->lit) {
        literal_field *lf = xcalloc(1, sizeof *lf);
        lf->data = op->data;
        lf->attr = op->attr_value;
        lf->size = op->static_size;
        lf->field = global;
        vec_push(&literal_fields, lf);
    } else
        op->item->field = global;
    return global;
}

void cg_data_reset(void)
{
    literal_fields.count = 0;
}

/* A receiving group whose table's DEPENDING ON item is part of the group
 * takes its maximum length (the object comes with the data). */
static bool odo_object_inside(data_item *group)
{
    data_item *odo = group && group->category == CAT_GROUP ? item_odo(group) : NULL;
    if (!odo || odo == group || !odo->depending)
        return false;
    for (data_item *up = odo->depending; up; up = up->parent)
        if (up == group)
            return true;
    return false;
}

static void receive_whole(operand *op, data_item *item)
{
    if (odo_object_inside(item)) {
        op->size = cg_i32(item->size);
        op->static_size = item->size;
    }
}

operand cg_receiving_operand(const ref *r)
{
    operand op = cg_operand(r);
    if (r->kind == REF_ITEM && !r->refmod_start)
        receive_whole(&op, r->item);
    return op;
}

operand cg_receiving_item(data_item *item)
{
    operand op = cg_item_operand(item);
    receive_whole(&op, item);
    return op;
}

/* Whether an item operand has the item's own attributes: only such a field is the item's (item->field). */
static bool own_attributes(const operand *op)
{
    if (!op->item)
        return true;
    cob_attr own;
    item_attr(op->item, &own);
    return cg_attr(&own) == op->attr_value;
}

anvil_value_t *cg_decimal_field(anvil_value_t *decimal)
{
    cob_attr attr = { COB_TYPE_NUMERIC_DECIMAL, COB_DIGITS_MAX, 0, COB_FLAG_SIGNED, '$', NULL };
    operand value = { 0 };
    value.attr = attr;
    value.data = cg_byte_pointer(decimal);
    value.size = cg_i32(COB_DECIMAL_SIZE);
    value.static_size = COB_DECIMAL_SIZE;
    value.numeric = true;
    return cg_field(&value);
}

anvil_value_t *cg_field(operand *op)
{
    if (op->field)
        return op->field;
    if (!op->attr_value)
        op->attr_value = cg_attr(&op->attr);
    if (operand_is_static(op) && own_attributes(op)) {
        op->field = op->item && op->item->field ? op->item->field : static_field(op);
        return op->field;
    }
    anvil_value_t *slot = cg_field_slot();
    cg_store(cg_byte_pointer(op->data), anvil_build_struct_gep(cg.ctx, cg.field_type, slot, 0, "data"));
    cg_store(cg_byte_pointer(op->attr_value), anvil_build_struct_gep(cg.ctx, cg.field_type, slot, 1, "attr"));
    cg_store(op->size, anvil_build_struct_gep(cg.ctx, cg.field_type, slot, 2, "size"));
    op->field = slot;
    return slot;
}

static bool literal_length(const expr *e, int *out)
{
    if (!e || e->kind != EXPR_OPERAND || e->operand->kind != REF_LITERAL || e->operand->lit.kind != LIT_NUMERIC)
        return false;
    *out = (int)literal_integer(&e->operand->lit);
    return true;
}

/* The most bytes an alphanumeric operand holds, known at compile time; -1 when it is not. */
static int operand_bound(const ref *r)
{
    int length;
    if (r->refmod_start && literal_length(r->refmod_length, &length))
        return length;
    int bound = -1;
    if (r->kind == REF_LITERAL)
        bound = (int)r->lit.length;
    else if (r->kind == REF_ITEM && r->item)
        bound = r->item->size;
    else if (r->kind == REF_FUNCTION)
        bound = cg_function_result_bound(r);
    if (bound >= 0 && r->refmod_start && literal_length(r->refmod_start, &length))
        bound -= length - 1;
    return bound;
}

int cg_function_result_bound(const ref *r)
{
    if (r->function == COB_FN_CHAR)
        return 1;
    if (r->function == COB_FN_CURRENT_DATE || r->function == COB_FN_WHEN_COMPILED)
        return COB_DATE_TIME_SIZE;
    int bound = 0;
    for (size_t i = 0; i < r->arguments.count; i++) {
        const expr *e = VEC_AT(r->arguments, i);
        int b = e && e->kind == EXPR_OPERAND ? operand_bound(e->operand) : -1;
        if (b < 0)
            return -1;
        bound = b > bound ? b : bound;
    }
    return bound;
}

anvil_value_t *cg_ref_field(const ref *r)
{
    operand op = cg_operand(r);
    return cg_field(&op);
}

bool ref_is_numeric(const ref *r)
{
    switch (r->kind) {
    case REF_LITERAL:
        return r->lit.kind == LIT_NUMERIC || (r->lit.kind == LIT_FIGURATIVE && r->lit.figurative == FIG_ZERO && !r->lit.all);
    case REF_FUNCTION: {
        if (r->refmod_start)
            return false;
        const function_info *info = function_by_code(r->function);
        if (info->result == FUNCTION_AS_ARGUMENTS) {
            for (size_t i = 0; i < r->arguments.count; i++)
                if (!expr_is_numeric(VEC_AT(r->arguments, i)))
                    return false;
            return true;
        }
        return info->result == FUNCTION_NUMERIC;
    }
    case REF_LENGTH_OF:
        return true;
    case REF_ADDRESS_OF:
        return false;
    case REF_ITEM:
        return !r->refmod_start && r->item && (r->item->category == CAT_NUMERIC || r->item->category == CAT_INDEX);
    }
    return false;
}

bool expr_is_numeric(const expr *e)
{
    if (e->kind != EXPR_OPERAND)
        return true;
    return ref_is_numeric(e->operand);
}
