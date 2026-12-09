/* Files: the record areas and descriptions, and every input-output
 * statement.  Each statement is one call of coblib's file interface
 * (cob_open, cob_read, ...), which returns the FILE STATUS as a number;
 * the conditional phrases and the USE procedures branch on it. */
#include "codegen.h"

#include <stdlib.h>
#include <string.h>

static anvil_type_t *desc_type(void)
{
    static anvil_type_t *type;
    static anvil_ctx_t *for_ctx;
    if (!type || for_ctx != cg.ctx) {
        anvil_type_t *members[] = { cg.ptr, cg.ptr, cg.ptr, cg.ptr, cg.ptr, cg.ptr, cg.ptr, cg.ptr, cg.ptr, cg.i32, cg.i32, cg.i32, cg.i32 };
        type = anvil_type_literal_struct(cg.ctx, members, sizeof members / sizeof members[0], false);
        for_ctx = cg.ctx;
    }
    return type;
}

/* cob_rdd_item, cob_rdd_key and cob_rdd_desc (coblib/cob_rdd.h). */
static anvil_type_t *rdd_item_type(void)
{
    anvil_type_t *members[] = { cg.ptr, cg.i32, cg.i32, cg.ptr };
    return anvil_type_literal_struct(cg.ctx, members, 4, false);
}

static anvil_type_t *rdd_key_type(void)
{
    anvil_type_t *members[] = { rdd_item_type(), cg.i32 };
    return anvil_type_literal_struct(cg.ctx, members, 2, false);
}

static anvil_type_t *rdd_desc_type(void)
{
    anvil_type_t *members[] = { cg.ptr, cg.i32, cg.i32, cg.i32, cg.i32, cg.i32, cg.i32, cg.ptr, cg.i32, cg.ptr, cg.i32 };
    return anvil_type_literal_struct(cg.ctx, members, sizeof members / sizeof members[0], false);
}

/* A field of the table: an item of the record, or the bytes between two. */
typedef struct table_field {
    const char *name;
    int offset;
    int length;
    cob_attr attr;
} table_field;

/* A field holds an item as a number when the item is DISPLAY, binary or packed and its scale lies within its digits (a
 * P picture's does not); any other item is held as its bytes. */
static table_field field_of(const data_item *item, int offset, int length)
{
    table_field field = { item && item->name ? item->name : "FILLER", offset, length, group_attr() };
    if (!item || length != item->size)
        return field;
    cob_attr attr;
    item_attr(item, &attr);
    bool stored = attr.type == COB_TYPE_NUMERIC_DISPLAY || attr.type == COB_TYPE_NUMERIC_BINARY || attr.type == COB_TYPE_NUMERIC_COMP5 ||
                  attr.type == COB_TYPE_NUMERIC_PACKED;
    if (stored && attr.scale >= 0 && attr.scale <= attr.digits)
        field.attr = attr;
    return field;
}

/* The elementary items of a record description from offset `at` on, each a field (a table, OCCURS, one field of its
 * bytes), and a FILLER field for the bytes between them. */
static void record_fields(const data_item *item, vec *fields, int *at)
{
    if (item->level == 88 || item->level == 66 || (item->redefines && item->level != 1))
        return;
    if (item->first_child && !item->occurs_max) {
        for (const data_item *child = item->first_child; child; child = child->next_sibling)
            record_fields(child, fields, at);
        return;
    }
    int length = item->occurs_max ? item->size * item->occurs_max : item->size;
    if (item->offset > *at) {
        table_field *gap = xmalloc(sizeof *gap);
        *gap = field_of(NULL, *at, item->offset - *at);
        vec_push(fields, gap);
    }
    table_field *field = xmalloc(sizeof *field);
    *field = field_of(item, item->offset, length);
    vec_push(fields, field);
    *at = item->offset + length;
}

static anvil_value_t *rdd_item(const char *name, int offset, int length, const cob_attr *attr)
{
    anvil_value_t *members[] = { cg_byte_pointer(cg_cstring(name)), cg_i32(offset), cg_i32(length), cg_byte_pointer(cg_attr(attr)) };
    return anvil_const_struct(cg.ctx, rdd_item_type(), members, 4);
}

static anvil_value_t *constant_array(const char *prefix, anvil_type_t *type, anvil_value_t **entries, size_t count)
{
    anvil_type_t *array = anvil_type_array(cg.ctx, type, count);
    char *name = cg_symbol(prefix);
    anvil_value_t *global = anvil_module_add_global(cg.module, name, array, ANVIL_LINK_INTERNAL);
    free(name);
    anvil_global_set_initializer(global, anvil_const_array(cg.ctx, type, entries, count));
    anvil_global_set_constant(global, true);
    return cg_byte_pointer(global);
}

/* The cob_rdd_desc of a relative or indexed file: the fields of its longest record description, its keys and the
 * digits of its RELATIVE KEY. */
static anvil_value_t *rdd_description(file_def *f)
{
    const data_item *longest = NULL;
    for (size_t i = 0; i < f->records.count; i++) {
        data_item *record = VEC_AT(f->records, i);
        if (!longest || record->size > longest->size)
            longest = record;
    }
    vec fields = { 0 };
    int at = 0;
    if (longest)
        record_fields(longest, &fields, &at);
    if (at < f->record_size) {
        table_field *rest = xmalloc(sizeof *rest);
        *rest = field_of(NULL, at, f->record_size - at);
        vec_push(&fields, rest);
    }
    anvil_value_t **items = xcalloc(fields.count ? fields.count : 1, sizeof *items);
    for (size_t i = 0; i < fields.count; i++) {
        table_field *field = VEC_AT(fields, i);
        items[i] = rdd_item(field->name, field->offset, field->length, &field->attr);
        free(field);
    }
    anvil_value_t *field_array = constant_array("fields", rdd_item_type(), items, fields.count);
    free(items);
    anvil_value_t *key_array = cg_null();
    if (f->keys.count) {
        anvil_value_t **keys = xcalloc(f->keys.count, sizeof *keys);
        for (size_t k = 0; k < f->keys.count; k++) {
            file_key *key = VEC_AT(f->keys, k);
            table_field field = field_of(key->item, key->item ? key->item->offset : 0, key->item ? key->item->size : 0);
            if (key->item && (key->item->section != SECTION_FILE || key->item->file != f || item_dimensions(key->item)))
                error_at(f->loc, "file '%s': a RECORD KEY is an item of the file's record, outside tables", f->name);
            anvil_value_t *members[] = { rdd_item(field.name, field.offset, field.length, &field.attr), cg_i32(key->duplicates ? 1 : 0) };
            keys[k] = anvil_const_struct(cg.ctx, rdd_key_type(), members, 2);
        }
        key_array = constant_array("keys", rdd_key_type(), keys, f->keys.count);
        free(keys);
    }
    int relative_digits = f->relative_key && f->relative_key->category == CAT_NUMERIC ? f->relative_key->digits - f->relative_key->scale : 0;
    anvil_value_t *members[] = {
        /* The name, organization, access and OPTIONAL are the cob_file_desc's (file.c fills them at OPEN). */
        cg_null(), cg_i32(0), cg_i32(0), cg_i32(0), cg_i32(f->record_min),
        cg_i32(f->record_size), cg_i32((int32_t)fields.count), field_array, cg_i32((int32_t)f->keys.count), key_array,
        cg_i32(relative_digits > 0 ? relative_digits : 0),
    };
    free(fields.items);
    char *name = cg_symbol("table");
    anvil_value_t *global = anvil_module_add_global(cg.module, name, rdd_desc_type(), ANVIL_LINK_INTERNAL);
    free(name);
    anvil_global_set_initializer(global, anvil_const_struct(cg.ctx, rdd_desc_type(), members, sizeof members / sizeof members[0]));
    anvil_global_set_constant(global, true);
    return cg_byte_pointer(global);
}

static anvil_value_t *static_field_of(data_item *item, const char *what, file_def *file)
{
    if (!item)
        return cg_null();
    if (item->section == SECTION_LINKAGE || item->section == SECTION_LOCAL || item_dimensions(item)) {
        error_at(file->loc, "file '%s': the %s item must be in WORKING-STORAGE or the FILE SECTION, outside tables", file->name, what);
        return cg_null();
    }
    operand op = cg_item_operand(item);
    return cg_byte_pointer(cg_field(&op));
}

static anvil_value_t *area_field(file_def *file)
{
    if (!file->record_field) {
        cob_attr group = group_attr();
        char *name = cg_symbol("record");
        anvil_value_t *global = anvil_module_add_global(cg.module, name, cg.field_type, ANVIL_LINK_INTERNAL);
        free(name);
        anvil_value_t *members[] = { file->area ? cg_byte_pointer(file->area) : cg_null(), cg_byte_pointer(cg_attr(&group)), cg_i32(file->record_size) };
        anvil_global_set_initializer(global, anvil_const_struct(cg.ctx, cg.field_type, members, 3));
        anvil_global_set_constant(global, true);
        file->record_field = global;
    }
    return file->record_field;
}

static anvil_value_t *optional_string(const char *text)
{
    return text ? cg_byte_pointer(cg_cstring(text)) : cg_null();
}

void file_program_storage(program *prog)
{
    for (size_t i = 0; i < prog->files.count; i++) {
        file_def *f = VEC_AT(prog->files, i);
        char *slot_name = cg_symbol("file");
        f->slot = anvil_module_add_global(cg.module, slot_name, cg.ptr, ANVIL_LINK_INTERNAL);
        anvil_global_set_initializer(f->slot, cg_null());
        free(slot_name);
        if (f->record_size) {
            unsigned char *spaces = xmalloc((size_t)f->record_size);
            memset(spaces, ' ', (size_t)f->record_size);
            f->area = cg_bytes(spaces, (size_t)f->record_size, true);
            free(spaces);
        }
    }
}

/* After the data storage: the descriptions point at items of it. */
void file_program_descriptions(program *prog)
{
    for (size_t i = 0; i < prog->files.count; i++) {
        file_def *f = VEC_AT(prog->files, i);
        bool table = !f->is_sort && (f->organization == ORG_RELATIVE || f->organization == ORG_INDEXED);
        const char *assign = f->file_id ? f->file_id : f->assign_name ? f->assign_name : f->name;
        anvil_value_t *assign_field = cg_null();
        if (f->is_printer)
            assign = cobcy_options.print_spool;
        else if (f->assign_item && !f->file_id)
            assign_field = static_field_of(f->assign_item, "ASSIGN", f);
        int32_t flags = (f->optional ? COB_FILE_OPTIONAL : 0) | (f->record_varying && f->organization == ORG_SEQUENTIAL ? COB_FILE_VARIABLE : 0);
        if (f->print_file && f->organization == ORG_SEQUENTIAL)
            flags |= COB_FILE_PRINT;
        int32_t organization = f->is_sort ? COB_ORG_SORT : (int32_t)f->organization;
        anvil_value_t *members[] = {
            optional_string(f->name),
            optional_string(assign),
            assign_field,
            f->record_size ? cg_byte_pointer(area_field(f)) : cg_null(),
            static_field_of(f->status, "FILE STATUS", f),
            static_field_of(f->depending, "RECORD DEPENDING", f),
            static_field_of(f->relative_key, "RELATIVE KEY", f),
            table ? rdd_description(f) : cg_null(),
            f->is_printer && cobcy_options.print_command && *cobcy_options.print_command ? optional_string(cobcy_options.print_command) : cg_null(),
            cg_i32(organization),
            cg_i32(f->access),
            cg_i32(f->record_min),
            cg_i32(flags),
        };
        char *name = cg_symbol("desc");
        f->desc = anvil_module_add_global(cg.module, name, desc_type(), ANVIL_LINK_INTERNAL);
        free(name);
        anvil_global_set_initializer(f->desc, anvil_const_struct(cg.ctx, desc_type(), members, sizeof members / sizeof members[0]));
        anvil_global_set_constant(f->desc, true);
    }
}

anvil_value_t *file_handle(file_def *file)
{
    return cg_load(cg.ptr, cg_byte_pointer(file->slot), "file");
}

void open_special_files(program *prog)
{
    for (size_t i = 0; i < prog->files.count; i++) {
        file_def *f = VEC_AT(prog->files, i);
        if (!f->is_special)
            continue;
        anvil_block_t *open = cg_block("open_special");
        anvil_block_t *ready = cg_block("special_open");
        anvil_value_t *handle = file_handle(f);
        cg_cond_branch(anvil_build_cmp_eq(cg.ctx, anvil_build_ptrtoint(cg.ctx, handle, cg.pointer_size == 4 ? cg.i32 : cg.i64, "handle"),
                                          cg.pointer_size == 4 ? cg_i32(0) : cg_i64(0), "closed"),
                       open, ready);
        cg_set_block(open);
        anvil_value_t *args[] = { f->slot, f->desc, cg_i32(COB_OPEN_OUTPUT), cg_i32(0) };
        rt_call(RT_OPEN, args, 4);
        anvil_build_br(cg.ctx, ready);
        cg_set_block(ready);
    }
}

/* The USE procedure for a file: its own, or one for every file. */
static bool in_program(const section *sec)
{
    for (size_t i = 0; i < cg.prog->sections.count; i++)
        if (VEC_AT(cg.prog->sections, i) == sec)
            return true;
    return false;
}

/* The USE procedure for every file open in `mode`, of this program. */
static section *mode_section(int mode)
{
    for (size_t i = 0; i < cg.prog->sections.count; i++) {
        section *sec = VEC_AT(cg.prog->sections, i);
        if (sec->declarative && sec->use_error && sec->use_mode == mode)
            return sec;
    }
    return NULL;
}

static bool has_use_procedure(file_def *file)
{
    if (file->use_section)
        return in_program(file->use_section);
    for (int mode = COB_OPEN_INPUT; mode <= COB_OPEN_IO; mode++)
        if (mode_section(mode))
            return true;
    return false;
}

/* What a statement on the file handles: its phrase, and the USE procedure
 * that runs for an error: the file's own, or one for the files open in a
 * mode (that of an OPEN, `open_mode`; else the mode the file is open in at
 * run time). */
static int32_t handled_mask(file_def *file, int phrase, int open_mode)
{
    if (file->use_section && in_program(file->use_section))
        return phrase | COB_HANDLES_ERROR;
    int32_t mask = phrase;
    for (int mode = COB_OPEN_INPUT; mode <= COB_OPEN_IO; mode++) {
        if (!mode_section(mode))
            continue;
        if (open_mode < 0)
            mask |= COB_HANDLES_IN_MODE << mode;
        else if (mode == open_mode)
            mask |= COB_HANDLES_ERROR;
    }
    return mask;
}

static void perform_if(anvil_value_t *condition, section *sec)
{
    anvil_block_t *run = cg_block("use_procedure");
    anvil_block_t *done = cg_block("use_done");
    cg_cond_branch(condition, run, done);
    cg_set_block(run);
    cg_perform_section(sec);
    anvil_build_br(cg.ctx, done);
    cg_set_block(done);
}

/* The status is unsuccessful and outside the class the statement's phrase
 * handles. */
static anvil_value_t *unhandled_failure(anvil_value_t *status, int phrase_class)
{
    anvil_value_t *failed = anvil_build_cmp_ge(cg.ctx, status, cg_i32(COB_STATUS_AT_END), "failed");
    if (!phrase_class)
        return failed;
    anvil_value_t *status_class = anvil_build_sdiv(cg.ctx, status, cg_i32(COB_STATUS_CLASS), "class");
    anvil_value_t *other = anvil_build_cmp_ne(cg.ctx, status_class, cg_i32(phrase_class), "other");
    return anvil_build_and(cg.ctx, failed, other, "unhandled");
}

/* After an I/O statement: the USE procedure runs for an unsuccessful status
 * that the statement's own phrase does not handle (`phrase_class`: the
 * status class AT END or INVALID KEY takes, 0 for none).  A file's own USE
 * procedure comes first; otherwise the one for the mode it is open in, or
 * for an OPEN the mode it opens in (`open_mode`, -1 for other statements),
 * or for a CLOSE the mode `mode_before` holds (a slot read before the file
 * closed; NULL: the file's mode now).  The status, failure and mode are read
 * again from memory after each PERFORM: a value computed before a PERFORM is
 * not available after its return point, which other paths reach. */
static anvil_value_t *use_procedure_in(file_def *file, anvil_value_t *status, int phrase_class, int open_mode, anvil_value_t *mode_before)
{
    if (!has_use_procedure(file))
        return status;
    anvil_value_t *saved = cg_alloca(cg.i32, "status");
    cg_store(status, saved);
    if (file->use_section) {
        perform_if(unhandled_failure(status, phrase_class), file->use_section);
        return cg_load_i32(saved);
    }
    for (int m = COB_OPEN_INPUT; m <= COB_OPEN_IO; m++) {
        section *sec = mode_section(m);
        if (!sec || (open_mode >= 0 && open_mode != m))
            continue;
        anvil_value_t *condition = unhandled_failure(cg_load_i32(saved), phrase_class);
        if (open_mode < 0) {
            anvil_value_t *args[] = { file->slot };
            anvil_value_t *mode = mode_before ? cg_load_i32(mode_before) : rt_call(RT_FILE_OPEN_MODE, args, 1);
            condition = anvil_build_and(cg.ctx, condition, anvil_build_cmp_eq(cg.ctx, mode, cg_i32(m), "in_mode"), "use_mode");
        }
        perform_if(condition, sec);
    }
    return cg_load_i32(saved);
}

static anvil_value_t *use_procedure(file_def *file, anvil_value_t *status, int phrase_class, int open_mode)
{
    return use_procedure_in(file, status, phrase_class, open_mode, NULL);
}

static void phrases(stmt *s, anvil_value_t *status, int phrase_class)
{
    if (!s->has_on && !s->has_not_on)
        return;
    anvil_value_t *status_class = anvil_build_sdiv(cg.ctx, status, cg_i32(COB_STATUS_CLASS), "class");
    anvil_value_t *taken = anvil_build_cmp_eq(cg.ctx, status_class, cg_i32(phrase_class), "exception");
    anvil_value_t *success = anvil_build_cmp_lt(cg.ctx, status, cg_i32(COB_STATUS_AT_END), "success");
    cg_phrase(s, taken, success);
}

void cg_open(stmt *s)
{
    for (size_t i = 0; i < s->u.open.files.count; i++) {
        open_file *o = VEC_AT(s->u.open.files, i);
        if (o->file->is_sort) {
            error_at(s->loc, "a sort file is not opened");
            continue;
        }
        int32_t mode = o->mode | (o->no_rewind ? COB_OPEN_NO_REWIND : 0);
        anvil_value_t *args[] = { o->file->slot, o->file->desc, cg_i32(mode), cg_i32(handled_mask(o->file, 0, o->mode)) };
        anvil_value_t *status = rt_call(RT_OPEN, args, 4);
        status = use_procedure(o->file, status, 0, o->mode);
    }
}

void cg_close(stmt *s)
{
    for (size_t i = 0; i < s->u.close.files.count; i++) {
        file_def *f = VEC_AT(s->u.close.files, i);
        intptr_t option = (intptr_t)VEC_AT(s->u.close.options, i);
        /* The mode the file was open in, read before CLOSE closes it: a USE procedure of that mode takes its error. */
        anvil_value_t *mode = NULL;
        if (has_use_procedure(f)) {
            anvil_value_t *mode_args[] = { f->slot };
            mode = cg_alloca(cg.i32, "open_mode");
            cg_store(rt_call(RT_FILE_OPEN_MODE, mode_args, 1), mode);
        }
        anvil_value_t *args[] = { f->slot, f->desc, cg_i32((int32_t)option), cg_i32(handled_mask(f, 0, -1)) };
        anvil_value_t *status = rt_call(RT_CLOSE, args, 4);
        use_procedure_in(f, status, 0, -1, mode);
    }
}

/* The implicit MOVE of a FROM phrase: the record receives as a MOVE's receiver does. */
static void move_from(const ref *from, data_item *record)
{
    operand source = cg_operand(from);
    operand target = cg_receiving_item(record);
    cg_move(&source, &target);
}

static void move_record_into(file_def *file, const ref *into, data_item *record)
{
    operand target = cg_receiving_operand(into);
    operand source;
    if (record)
        source = cg_item_operand(record);
    else {
        memset(&source, 0, sizeof source);
        source.field = area_field(file);
    }
    cg_move(&source, &target);
}

static int key_index(file_def *file, data_item *key)
{
    for (size_t k = 0; k < file->keys.count; k++) {
        file_key *fk = VEC_AT(file->keys, k);
        if (fk->item == key)
            return (int)k;
    }
    /* An item at the key's place in the record area: of the key's record, or of another record of the file (the
     * records of an FD share one area). */
    for (size_t k = 0; k < file->keys.count; k++) {
        file_key *fk = VEC_AT(file->keys, k);
        if (!fk->item || !key || !fk->item->record || !key->record || key->record->file != file)
            continue;
        if (fk->item->offset - fk->item->record->offset == key->offset - key->record->offset)
            return (int)k;
    }
    return -1;
}

void cg_read(stmt *s)
{
    file_def *f = s->u.read.file;
    if (!f)
        return;
    int how = s->u.read.how;
    if (how < 0)
        how = f->access == COB_ACCESS_SEQUENTIAL ? COB_READ_NEXT : COB_READ_KEY;
    if (f->organization != ORG_RELATIVE && f->organization != ORG_INDEXED)
        how = how == COB_READ_KEY ? COB_READ_NEXT : how;
    int key = 0;
    if (s->u.read.key) {
        key = key_index(f, s->u.read.key);
        if (key < 0) {
            error_at(s->loc, "READ ... KEY: '%s' is not a key of file '%s'", s->u.read.key->name, f->name);
            key = 0;
        }
    }
    int phrase_class = how == COB_READ_KEY ? COB_STATUS_CLASS_INVALID_KEY : COB_STATUS_CLASS_AT_END;
    int phrase = s->has_on ? (how == COB_READ_KEY ? COB_HANDLES_INVALID_KEY : COB_HANDLES_AT_END) : 0;
    anvil_value_t *args[] = { f->slot, f->desc, cg_i32(how), cg_i32(key), cg_i32(handled_mask(f, phrase, -1)) };
    anvil_value_t *status = rt_call(RT_READ, args, 5);
    if (s->u.read.into) {
        anvil_block_t *copy = cg_block("read_into");
        anvil_block_t *done = cg_block("read_into_done");
        cg_cond_branch(anvil_build_cmp_lt(cg.ctx, status, cg_i32(COB_STATUS_AT_END), "read"), copy, done);
        cg_set_block(copy);
        move_record_into(f, s->u.read.into, f->records.count == 1 ? VEC_AT(f->records, 0) : NULL);
        anvil_build_br(cg.ctx, done);
        cg_set_block(done);
    }
    status = use_procedure(f, status, s->has_on ? phrase_class : 0, -1);
    phrases(s, status, phrase_class);
}

static anvil_value_t *record_size(file_def *file, data_item *record)
{
    if (file->depending) {
        ref r = { REF_ITEM, file->loc, file->depending, { 0 }, NULL, NULL, { 0 }, 0, { 0 } };
        expr e = { EXPR_OPERAND, file->loc, NULL, NULL, &r };
        return anvil_build_trunc(cg.ctx, cg_integer(&e), cg.i32, "size");
    }
    anvil_value_t *size = cg_item_size(record);
    return size ? size : cg_i32(record->size);
}

void cg_write(stmt *s)
{
    file_def *f = s->u.write.file;
    data_item *record = s->u.write.record;
    if (!f || !record)
        return;
    if (f->is_sort) {
        error_at(s->loc, "records go to a sort file with RELEASE");
        return;
    }
    if (s->u.write.from)
        move_from(s->u.write.from, record);
    anvil_value_t *size = record_size(f, record);
    int phrase = s->has_on ? COB_HANDLES_INVALID_KEY : 0;
    anvil_value_t *status;
    if (s->kind == ST_REWRITE) {
        anvil_value_t *args[] = { f->slot, f->desc, size, cg_i32(handled_mask(f, phrase, -1)) };
        status = rt_call(RT_REWRITE, args, 4);
    } else {
        anvil_value_t *lines = cg_i32(0);
        int advancing = s->u.write.advancing;
        if ((advancing == COB_ADVANCE_BEFORE || advancing == COB_ADVANCE_AFTER) && s->u.write.lines)
            lines = anvil_build_trunc(cg.ctx, cg_integer(s->u.write.lines), cg.i32, "lines");
        anvil_value_t *args[] = { f->slot, f->desc, size, cg_i32(advancing), lines, cg_i32(handled_mask(f, phrase, -1)) };
        status = rt_call(RT_WRITE, args, 6);
    }
    status = use_procedure(f, status, s->has_on ? COB_STATUS_CLASS_INVALID_KEY : 0, -1);
    phrases(s, status, COB_STATUS_CLASS_INVALID_KEY);
}

void cg_delete(stmt *s)
{
    file_def *f = s->u.del.file;
    if (!f)
        return;
    int phrase = s->has_on ? COB_HANDLES_INVALID_KEY : 0;
    anvil_value_t *args[] = { f->slot, f->desc, cg_i32(handled_mask(f, phrase, -1)) };
    anvil_value_t *status = rt_call(RT_DELETE, args, 3);
    status = use_procedure(f, status, s->has_on ? COB_STATUS_CLASS_INVALID_KEY : 0, -1);
    phrases(s, status, COB_STATUS_CLASS_INVALID_KEY);
}

void cg_start(stmt *s)
{
    file_def *f = s->u.start.file;
    if (!f)
        return;
    int key = 0;
    int length = 0;
    if (s->u.start.key && f->organization == ORG_INDEXED) {
        key = key_index(f, s->u.start.key);
        if (key < 0) {
            error_at(s->loc, "START: '%s' is not a key (or its leading part) of file '%s'", s->u.start.key->name, f->name);
            key = 0;
        } else {
            file_key *fk = VEC_AT(f->keys, key);
            if (fk->item && s->u.start.key->size < fk->item->size)
                length = s->u.start.key->size;
        }
    }
    int phrase = s->has_on ? COB_HANDLES_INVALID_KEY : 0;
    anvil_value_t *args[] = { f->slot, f->desc, cg_i32(s->u.start.relation), cg_i32(key), cg_i32(length), cg_i32(handled_mask(f, phrase, -1)) };
    anvil_value_t *status = rt_call(RT_START, args, 6);
    status = use_procedure(f, status, s->has_on ? COB_STATUS_CLASS_INVALID_KEY : 0, -1);
    phrases(s, status, COB_STATUS_CLASS_INVALID_KEY);
}

void cg_sort(stmt *s)
{
    file_def *sd = s->u.sort.file;
    if (!sd)
        return;
    if (!sd->is_sort) {
        error_at(s->loc, "SORT and MERGE use a sort file (SD)");
        return;
    }
    size_t count = s->u.sort.keys.count;
    anvil_type_t *keys_type = anvil_type_array(cg.ctx, cg.ptr, count ? count : 1);
    anvil_value_t *keys = cg_alloca(keys_type, "sort_keys");
    int32_t *descending = xcalloc(count ? count : 1, sizeof *descending);
    for (size_t i = 0; i < count; i++) {
        sort_key *k = VEC_AT(s->u.sort.keys, i);
        anvil_value_t *field = cg_null();
        if (k->key->item && k->key->item->record && k->key->item->record->file == sd && !item_dimensions(k->key->item))
            field = cg_byte_pointer(cg_ref_field(k->key));
        else
            error_at(k->key->loc, "a sort key is an item of the sort file's record, outside tables");
        anvil_value_t *index[] = { cg_i32(0), cg_i32((int32_t)i) };
        cg_store(field, anvil_build_gep(cg.ctx, keys_type, keys, index, 2, "key"));
        descending[i] = k->descending;
    }
    enum { DIRECTION_SIZE = sizeof(int32_t) };
    unsigned char *bytes = xcalloc(count ? count : 1, DIRECTION_SIZE);
    for (size_t i = 0; i < count; i++)
        target_integer((uint32_t)descending[i], DIRECTION_SIZE, cg.big_endian, bytes + i * DIRECTION_SIZE);
    anvil_value_t *directions = cg_bytes(bytes, (count ? count : 1) * DIRECTION_SIZE, false);
    free(bytes);
    free(descending);
    anvil_value_t *init[] = { sd->slot, sd->desc, cg_i32((int32_t)count), keys, directions };
    rt_call(RT_SORT_INIT, init, 5);
    if (s->u.sort.input_from)
        cg_perform_procedures(s->u.sort.input_from, s->u.sort.input_thru);
    for (size_t i = 0; i < s->u.sort.using_files.count; i++) {
        file_def *f = VEC_AT(s->u.sort.using_files, i);
        anvil_value_t *args[] = { sd->slot, f->slot, f->desc };
        rt_call(RT_SORT_USING, args, 3);
    }
    if (s->u.sort.output_from)
        cg_perform_procedures(s->u.sort.output_from, s->u.sort.output_thru);
    size_t giving = s->u.sort.giving_files.count;
    if (giving) {
        anvil_value_t **slots = xcalloc(giving, sizeof *slots);
        anvil_value_t **descs = xcalloc(giving, sizeof *descs);
        for (size_t i = 0; i < giving; i++) {
            file_def *f = VEC_AT(s->u.sort.giving_files, i);
            slots[i] = cg_byte_pointer(f->slot);
            descs[i] = cg_byte_pointer(f->desc);
        }
        anvil_value_t *args[] = { sd->slot, cg_i32((int32_t)giving), constant_array("giving", cg.ptr, slots, giving),
                                  constant_array("giving", cg.ptr, descs, giving) };
        rt_call(RT_SORT_GIVING, args, 4);
        free(slots);
        free(descs);
    }
    anvil_value_t *close[] = { sd->slot };
    rt_call(RT_SORT_CLOSE, close, 1);
}

void cg_release(stmt *s)
{
    data_item *record = s->u.release.record;
    if (!record || !record->file || !record->file->is_sort) {
        error_at(s->loc, "RELEASE names a record of a sort file");
        return;
    }
    if (s->u.release.from)
        move_from(s->u.release.from, record);
    anvil_value_t *args[] = { record->file->slot };
    rt_call(RT_SORT_RELEASE, args, 1);
}

void cg_return(stmt *s)
{
    file_def *f = s->u.ret.file;
    if (!f || !f->is_sort) {
        error_at(s->loc, "RETURN names a sort file");
        return;
    }
    anvil_value_t *args[] = { f->slot, cg_i32(s->has_on ? COB_HANDLES_AT_END : 0) };
    anvil_value_t *status = rt_call(RT_SORT_RETURN, args, 2);
    if (s->u.ret.into) {
        anvil_block_t *copy = cg_block("return_into");
        anvil_block_t *done = cg_block("return_into_done");
        cg_cond_branch(anvil_build_cmp_lt(cg.ctx, status, cg_i32(COB_STATUS_AT_END), "returned"), copy, done);
        cg_set_block(copy);
        move_record_into(f, s->u.ret.into, f->records.count == 1 ? VEC_AT(f->records, 0) : NULL);
        anvil_build_br(cg.ctx, done);
        cg_set_block(done);
    }
    phrases(s, status, COB_STATUS_CLASS_AT_END);
}
