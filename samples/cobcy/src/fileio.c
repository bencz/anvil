/* Files: SELECT and FD entries, special names, OPEN, CLOSE, READ, WRITE and
 * REWRITE.  Each file has a handle slot (a pointer global the run-time
 * library fills on OPEN) and a constant cob_file_desc describing it. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>

static cobol_file **files;
static size_t file_count;
static cobol_file *selecting;
static cobol_file *awaiting_record;

typedef struct read_context {
    anvil_block_t *merge;
} read_context;

static read_context *reads;
static size_t read_count;

bool file_is_keyed(const cobol_file *file)
{
    return file->organization == COB_ORG_RELATIVE || file->organization == COB_ORG_INDEXED;
}

static cobol_file *new_file(const char *name)
{
    symbol *sym = symbol_add(name, SYM_FILE);
    if (!sym)
        return NULL;
    cobol_file *file = xcalloc(1, sizeof *file);
    file->symbol = sym;
    file->organization = COB_ORG_SEQUENTIAL;
    file->access = COB_ACCESS_SEQUENTIAL;
    sym->file = file;
    files = xrealloc(files, (file_count + 1) * sizeof *files);
    files[file_count++] = file;
    return file;
}

static void assign(cobol_file *file, const char *device)
{
    free(file->data_name);
    if (strcmp(device, "printer") == 0) {
        file->data_name = xstrdup(cobcy_options.print_spool);
        file->print_command = cobcy_options.print_command;
    } else
        file->data_name = xstrdup(device);
}

/* SPECIAL-NAMES: "device IS name" opens `name` for output for the whole
 * run; the device "printer" is the print spool. */
void sem_special_name(void)
{
    stack_entry name = pop_token();
    stack_entry device = pop_token();
    cobol_file *file = new_file(name.text ? name.text : "");
    if (file) {
        assign(file, device.text ? device.text : "");
        file->special = true;
    }
    free_token(&name);
    free_token(&device);
}

void sem_select_begin(void)
{
    stack_entry device = pop_token();
    stack_entry name = pop_token();
    selecting = new_file(name.text ? name.text : "");
    if (selecting)
        assign(selecting, device.text ? device.text : "");
    free_token(&device);
    free_token(&name);
}

/* The access mode, whatever the order of the clauses: sequential by
 * default, any for a relative file, sequential for a sequential file and
 * random (by key) for an indexed one. */
void sem_select_end(void)
{
    if (!selecting)
        return;
    if (selecting->organization == COB_ORG_SEQUENTIAL || selecting->organization == COB_ORG_LINE_SEQUENTIAL) {
        if (selecting->access != COB_ACCESS_SEQUENTIAL)
            cob_warning("the access mode of a sequential file is sequential");
        selecting->access = COB_ACCESS_SEQUENTIAL;
    } else if (selecting->organization == COB_ORG_INDEXED) {
        if (selecting->access_given && selecting->access == COB_ACCESS_SEQUENTIAL)
            cob_warning("indexed files are accessed by key: access mode set to random");
        selecting->access = COB_ACCESS_RANDOM;
    }
    selecting = NULL;
}

void sem_file_status(void)
{
    sem_discard(1);
    sem_not_implemented("FILE STATUS");
}

void sem_access_mode(int32_t access)
{
    if (selecting) {
        selecting->access = access;
        selecting->access_given = true;
    }
}

void sem_organization(int32_t organization)
{
    if (selecting)
        selecting->organization = organization;
}

/* RELATIVE KEY and RECORD KEY; the index of an indexed file is <key>.ndx. */
void sem_record_key(void)
{
    stack_entry key = pop_token();
    if (selecting && key.text) {
        free(selecting->key_name);
        free(selecting->index_name);
        selecting->key_name = xstrdup(key.text);
        selecting->index_name = xcalloc(strlen(key.text) + 5, 1);
        strcpy(selecting->index_name, key.text);
        strcat(selecting->index_name, ".ndx");
    }
    free_token(&key);
}

void sem_file_description(void)
{
    stack_entry device = pop_token();
    stack_entry name = pop_token();
    symbol *sym = symbol_find(name.text ? name.text : "");
    if (!sym || sym->kind != SYM_FILE)
        cob_error("FD for '%s', which no SELECT names", name.text ? name.text : "");
    else {
        if (device.text && device.text[0])
            assign(sym->file, device.text);
        if (awaiting_record)
            cob_error("FD without a record description");
        awaiting_record = sym->file;
    }
    close_records(0);
    free_token(&device);
    free_token(&name);
}

/* The first record described after an FD is the file's record area. */
void sem_file_record(void)
{
    stack_entry *name = top_token();
    if (awaiting_record && name && name->kind == SE_IDENTIFIER)
        awaiting_record->record_name = xstrdup(name->text);
    awaiting_record = NULL;
}

/* " name C|N length decimals" for each elementary item, as relative and
 * indexed files describe their fields; the length is the edited width. */
static void append_signature(char **text, size_t *length, const symbol *item)
{
    if (item->kind == SYM_RECORD) {
        for (size_t i = 0; i < item->child_count; i++)
            append_signature(text, length, item->children[i]);
        return;
    }
    char *field = c_name("", item->name);
    char entry[256];
    int written = snprintf(entry, sizeof entry, " %.10s %c %zu %u", field, picture_is_numeric(&item->pic) ? 'N' : 'C',
                           strlen(item->pic.text), item->pic.digits_after);
    free(field);
    *text = xrealloc(*text, *length + (size_t)written + 1);
    memcpy(*text + *length, entry, (size_t)written + 1);
    *length += (size_t)written;
}

static symbol *file_record(const cobol_file *file)
{
    symbol *record = file->record_name ? symbol_find(file->record_name) : NULL;
    return record && (record->kind == SYM_RECORD || record->kind == SYM_VARIABLE) ? record : NULL;
}

static anvil_value_t *optional_string(const char *text)
{
    return text ? cg_string(text) : anvil_const_null(cg.ctx, cg.pointer);
}

static void define_file(cobol_file *file)
{
    bool keyed = file_is_keyed(file);
    symbol *record = file_record(file);
    if (record)
        record->record_file = file;
    else if (!file->special)
        cob_error("file '%s' has no record description", file->symbol->name);
    if (file->organization == COB_ORG_INDEXED && !file->key_name)
        cob_error("indexed file '%s' has no RECORD KEY", file->symbol->name);

    char *signature = NULL;
    size_t signature_length = 0;
    if (keyed && record)
        append_signature(&signature, &signature_length, record);

    char *slot_name = c_name("cobol_file_", file->symbol->name);
    file->slot = cg_global(slot_name, cg.pointer);
    anvil_global_set_initializer(file->slot, anvil_const_null(cg.ctx, cg.pointer));
    free(slot_name);

    anvil_value_t *fields[] = {
        cg_string(file->data_name ? file->data_name : ""),
        optional_string(file->organization == COB_ORG_INDEXED ? file->index_name : NULL),
        optional_string(signature),
        optional_string(file->print_command),
        cg_i32(file->organization),
        cg_i32(file->access),
    };
    char *desc_name = c_name("cobol_desc_", file->symbol->name);
    file->desc = cg_global(desc_name, rt_file_desc_type());
    if (!anvil_global_set_initializer(file->desc, anvil_const_struct(cg.ctx, rt_file_desc_type(), fields, 6)))
        cob_error("cannot describe file '%s': %s", file->symbol->name, anvil_ctx_get_error(cg.ctx));
    anvil_global_set_constant(file->desc, true);
    free(desc_name);
    free(signature);
}

void files_finish_declarations(void)
{
    if (awaiting_record)
        cob_error("FD without a record description");
    for (size_t i = 0; i < file_count; i++)
        define_file(files[i]);
}

anvil_value_t *file_handle(const cobol_file *file)
{
    return anvil_build_load(cg.ctx, cg.pointer, file->slot, file->symbol->name);
}

static void open_file(const cobol_file *file, int32_t mode)
{
    anvil_value_t *args[] = { file->slot, file->desc, cg_i32(mode) };
    rt_call(RT_OPEN, args, 3);
}

/* Special names stay open for the whole run; cob_stop_run and cob_finish
 * close them with every other open file. */
void open_special_files(void)
{
    for (size_t i = 0; i < file_count; i++)
        if (files[i]->special)
            open_file(files[i], COB_OPEN_OUTPUT);
    free(files);
    files = NULL;
    file_count = 0;
}

static cobol_file *lookup_file(const char *name)
{
    symbol *sym = symbol_find(name);
    if (!sym || sym->kind != SYM_FILE) {
        cob_error("'%s' is not a file", name);
        return NULL;
    }
    return sym->file;
}

void sem_open(int32_t mode)
{
    size_t count;
    stack_entry *names = pop_list(&count);
    for (size_t i = 0; i < count; i++) {
        cobol_file *file = lookup_file(names[i].text);
        if (file)
            open_file(file, mode);
    }
    free_list(names, count);
}

void sem_close(void)
{
    size_t count;
    stack_entry *names = pop_list(&count);
    for (size_t i = 0; i < count; i++) {
        cobol_file *file = lookup_file(names[i].text);
        if (file) {
            anvil_value_t *args[] = { file->slot };
            rt_call(RT_CLOSE, args, 1);
        }
    }
    free_list(names, count);
}

/* READ and WRITE name the file or its record. */
static cobol_file *file_of(const char *name)
{
    symbol *sym = symbol_find(name);
    if (sym && sym->kind == SYM_FILE)
        return sym->file;
    if (sym && (sym->kind == SYM_RECORD || sym->kind == SYM_VARIABLE) && sym->record_file)
        return sym->record_file;
    cob_error("'%s' is neither a file nor the record of one", name);
    return NULL;
}

static void set_key(const cobol_file *file, anvil_value_t *handle)
{
    symbol *key = file->key_name ? lookup_variable(file->key_name) : NULL;
    if (!key) {
        cob_error("file '%s' has no usable key", file->symbol->name);
        return;
    }
    if (key->pic.kind == PIC_INTEGER) {
        operand op = item_operand(key);
        anvil_value_t *args[] = { handle, operand_value(&op), picture_value(key) };
        rt_call(RT_SET_KEY_INT, args, 3);
    } else if (key->pic.kind == PIC_STRING) {
        anvil_value_t *args[] = { handle, data_address(key), cg_i32((int32_t)key->pic.size) };
        rt_call(RT_SET_KEY_ALNUM, args, 3);
    } else
        cob_error("the key of file '%s' must be an integer or alphanumeric item", file->symbol->name);
}

void sem_read(void)
{
    stack_entry name = pop_token();
    cobol_file *file = file_of(name.text ? name.text : "");
    anvil_block_t *at_end = cg_block("at_end");
    anvil_block_t *merge = cg_block("read_done");
    if (file) {
        symbol *record = file_record(file);
        anvil_value_t *handle = file_handle(file);
        if (file->access != COB_ACCESS_SEQUENTIAL)
            set_key(file, handle);
        rt_call(RT_READ_BEGIN, &handle, 1);
        if (record)
            read_item(handle, record);
        rt_call(RT_READ_END, &handle, 1);
        anvil_value_t *ended = anvil_build_cmp_ne(cg.ctx, rt_call(RT_AT_END, &handle, 1), cg_i32(0), "ended");
        anvil_build_br_cond(cg.ctx, ended, at_end, merge);
    } else
        anvil_build_br(cg.ctx, merge);
    cg_set_block(at_end);
    reads = xrealloc(reads, (read_count + 1) * sizeof *reads);
    reads[read_count++].merge = merge;
    free_token(&name);
}

void sem_read_end(void)
{
    anvil_block_t *merge = reads[--read_count].merge;
    anvil_build_br(cg.ctx, merge);
    cg_set_block(merge);
    if (!read_count) {
        free(reads);
        reads = NULL;
    }
}

/* WRITE record [FROM item]: the fields of the FROM item, if given, else of
 * the record.  An indexed WRITE, and a random REWRITE, set the key first. */
void sem_write(bool rewrite)
{
    stack_entry source = pop_token();
    stack_entry name = pop_token();
    cobol_file *file = file_of(name.text ? name.text : "");
    symbol *data = NULL;
    if (file)
        data = source.text && source.text[0] ? lookup_data(source.text) : file_record(file);
    if (file && rewrite && !file_is_keyed(file)) {
        cob_error("REWRITE of the sequential file '%s' is not supported", file->symbol->name);
        data = NULL;
    }
    if (file && data) {
        anvil_value_t *handle = file_handle(file);
        bool keyed = file->organization == COB_ORG_INDEXED ||
                     (rewrite && file->organization == COB_ORG_RELATIVE && file->access != COB_ACCESS_SEQUENTIAL);
        if (keyed)
            set_key(file, handle);
        rt_call(rewrite ? RT_REWRITE_BEGIN : RT_WRITE_BEGIN, &handle, 1);
        write_item(handle, data);
        rt_call(RT_WRITE_END, &handle, 1);
    }
    free_token(&source);
    free_token(&name);
}
