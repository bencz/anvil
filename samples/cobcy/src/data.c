/* The data division.  An elementary item is an int64 (an integer picture),
 * a double (a picture with an implied point 'v') or an array of bytes (an
 * alphanumeric picture, one byte per character position).  A group item is
 * an ANVIL struct of its items, laid out by the target's data layout, and
 * every level-01 or level-77 item is an internal global.  VALUE clauses
 * become MOVEs at the start of the program. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>

typedef struct initial_value {
    symbol *item;
    stack_entry value;
} initial_value;

static symbol **open_records;
static size_t open_count;
static size_t open_capacity;
static initial_value *initial_values;
static size_t initial_count;

static void add_figurative(const char *name, const char *pic, figurative kind)
{
    symbol *sym = symbol_add(name, SYM_VARIABLE);
    picture_set(&sym->pic, pic);
    sym->figurative = kind;
}

void sem_start_program(void)
{
    char space_picture[32];
    snprintf(space_picture, sizeof space_picture, "x(%d)", SPACE_LENGTH);
    add_figurative("_space_var", space_picture, FIG_SPACE);
    add_figurative("_zero_var", "9", FIG_ZERO);
}

void sem_discard(size_t count)
{
    for (size_t i = 0; i < count; i++) {
        stack_entry entry = pop_token();
        free_token(&entry);
    }
}

void sem_program_name(void)
{
    stack_entry name = pop_token();
    if (name.kind != SE_IDENTIFIER)
        cob_error("the program name must be one word");
    free_token(&name);
}

void sem_object_computer(void)
{
    stack_entry entry = pop_token();
    if (entry.kind == SE_INTEGER) {
        free_token(&entry);
        entry = pop_token();
    }
    if (entry.kind != SE_IDENTIFIER)
        cob_error("target computer name expected");
    free_token(&entry);
}

static anvil_type_t *item_type(const symbol *item)
{
    if (item->kind == SYM_RECORD)
        return item->type;
    switch (item->pic.kind) {
    case PIC_INTEGER:
        return cg.i64;
    case PIC_FLOAT:
        return cg.f64;
    default:
        return anvil_type_array(cg.ctx, cg.byte, item->pic.size ? item->pic.size : 1);
    }
}

static void define_storage(symbol *item)
{
    item->type = item_type(item);
    char *name = c_name("cobol_data_", item->name);
    item->global = cg_global(name, item->type);
    free(name);
    /* Zero storage; VALUE clauses are stored by the start-up code. */
    if (!item->global || !anvil_global_set_initializer(item->global, anvil_const_zero(cg.ctx, item->type)))
        cob_error("cannot define the storage of '%s': %s", item->name, anvil_ctx_get_error(cg.ctx));
}

static void add_child(symbol *parent, symbol *child)
{
    parent->children = xrealloc(parent->children, (parent->child_count + 1) * sizeof *parent->children);
    child->field_index = (unsigned)parent->child_count;
    child->parent = parent;
    parent->children[parent->child_count++] = child;
}

static void close_record(symbol *record)
{
    if (record->child_count == 0) {
        cob_error("group item '%s' has no elementary items", record->name);
        record->kind = SYM_VARIABLE;
        picture_set(&record->pic, "x");
        if (!record->parent)
            define_storage(record);
        return;
    }
    anvil_type_t **fields = xcalloc(record->child_count, sizeof *fields);
    for (size_t i = 0; i < record->child_count; i++)
        fields[i] = item_type(record->children[i]);
    record->type = anvil_type_literal_struct(cg.ctx, fields, record->child_count, false);
    free(fields);
    if (!record->parent)
        define_storage(record);
}

/* Closes the open group items whose level is not below `level`. */
void close_records(int level)
{
    while (open_count && open_records[open_count - 1]->level >= level)
        close_record(open_records[--open_count]);
}

void sem_data_item(void)
{
    stack_entry value = pop_token();
    stack_entry pic = pop_token();
    stack_entry name = pop_token();
    stack_entry level = pop_token();
    if (name.kind != SE_IDENTIFIER || level.kind != SE_INTEGER) {
        cob_error("malformed data description");
        goto done;
    }
    if (level.ival == 66 || level.ival == 88) {
        cob_error("level %d items are not supported", (int)level.ival);
        goto done;
    }
    /* A level-77 item stands alone, like a level-01 one. */
    close_records(level.ival == 77 ? 0 : (int)level.ival);
    symbol *item = symbol_add(name.text, pic.kind == SE_NULL ? SYM_RECORD : SYM_VARIABLE);
    if (!item)
        goto done;
    item->level = (int)level.ival;
    if (open_count && level.ival != 77)
        add_child(open_records[open_count - 1], item);
    if (item->kind == SYM_RECORD) {
        if (open_count == open_capacity) {
            open_capacity = open_capacity ? open_capacity * 2 : 8;
            open_records = xrealloc(open_records, open_capacity * sizeof *open_records);
        }
        open_records[open_count++] = item;
    } else {
        if (!picture_set(&item->pic, pic.text))
            picture_set(&item->pic, "x");
        if (!item->parent)
            define_storage(item);
    }
    if (value.kind != SE_NULL) {
        if (item->kind == SYM_RECORD)
            cob_error("VALUE on group item '%s'", item->name);
        initial_values = xrealloc(initial_values, (initial_count + 1) * sizeof *initial_values);
        initial_values[initial_count].item = item;
        initial_values[initial_count].value = value;
        initial_count++;
        value.text = NULL;
    }
done:
    free_token(&value);
    free_token(&pic);
    free_token(&name);
    free_token(&level);
}

void initialize_values(void)
{
    for (size_t i = 0; i < initial_count; i++) {
        operand source;
        if (initial_values[i].item->kind == SYM_VARIABLE && operand_from_entry(&initial_values[i].value, &source))
            move_operand(&source, initial_values[i].item);
        free_token(&initial_values[i].value);
    }
    free(initial_values);
    initial_values = NULL;
    initial_count = 0;
    free(open_records);
    open_records = NULL;
    open_capacity = 0;
}
