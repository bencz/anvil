/* The screen: SCREEN SECTION items as tables of cob_screen_item
 * (coblib/cob_screen.h), DISPLAY and ACCEPT of a screen, and the extended
 * DISPLAY and ACCEPT of literals and items AT a LINE and COLUMN.  A table
 * is a writable global: before each call the statement stores into it what
 * the program's data gives (the FROM, TO and USING fields, a LINE, COLUMN
 * or color that is an identifier). */
#include "codegen.h"

#include <stdlib.h>
#include <string.h>

/* The members of cob_screen_item: four pointers, then int32_t ones. */
enum {
    ENTRY_TEXT,
    ENTRY_ATTR,
    ENTRY_FROM,
    ENTRY_TO,
    ENTRY_KIND,
    ENTRY_PARENT,
    ENTRY_FLAGS,
    ENTRY_LINE,
    ENTRY_COLUMN,
    ENTRY_FOREGROUND,
    ENTRY_BACKGROUND,
    ENTRY_LENGTH,
    ENTRY_PROMPT,
    ENTRY_MEMBERS
};

/* An AT position item or literal of more than four digits is LLLCCC. */
enum { SHORT_POSITION = 100, LONG_POSITION = 1000, SHORT_POSITION_DIGITS = 4 };

static anvil_type_t *entry_type(void)
{
    anvil_type_t *members[ENTRY_MEMBERS];
    for (int i = 0; i < ENTRY_MEMBERS; i++)
        members[i] = i <= ENTRY_TO ? cg.ptr : cg.i32;
    return anvil_type_literal_struct(cg.ctx, members, ENTRY_MEMBERS, false);
}

/* What one entry of a table shows. */
typedef struct entry {
    int kind;
    int parent;
    const literal *text;
    cob_attr attr;
    bool has_attr;
    int length;
    const ref *from;
    const ref *to;
    const screen_info *info;
    int flags;
} entry;

/* A literal operand's value: a constant when it is a literal, else -1
 * (`absent` when not given) and the statement stores it. */
static int32_t constant_of(const expr *e, int32_t absent)
{
    if (!e)
        return absent;
    if (e->kind == EXPR_OPERAND && e->operand->kind == REF_LITERAL && e->operand->lit.kind == LIT_NUMERIC) {
        int64_t value = literal_integer(&e->operand->lit);
        if (value < 0 || value > INT32_MAX) {
            error_at(e->loc, "a screen position or color is an unsigned integer");
            return absent;
        }
        return (int32_t)value;
    }
    return absent;
}

static bool is_constant(const expr *e)
{
    return !e || (e->kind == EXPR_OPERAND && e->operand->kind == REF_LITERAL);
}

/* The field an item shows on the screen: its own picture, a binary,
 * packed or overpunched number as digits after a separate sign. */
static void field_attr(const data_item *item, cob_attr *attr, int *length)
{
    item_attr(item, attr);
    *length = item->size;
    bool binary = attr->type == COB_TYPE_NUMERIC_BINARY || attr->type == COB_TYPE_NUMERIC_COMP5 || attr->type == COB_TYPE_NUMERIC_PACKED;
    bool punched = attr->type == COB_TYPE_NUMERIC_DISPLAY && (attr->flags & COB_FLAG_SIGNED) && !(attr->flags & COB_FLAG_SIGN_SEPARATE);
    if (binary || punched) {
        bool is_signed = attr->flags & COB_FLAG_SIGNED;
        attr->type = COB_TYPE_NUMERIC_DISPLAY;
        attr->flags = (is_signed ? COB_FLAG_SIGNED | COB_FLAG_SIGN_LEADING | COB_FLAG_SIGN_SEPARATE : 0) | (attr->flags & COB_FLAG_DECIMAL_COMMA);
        *length = attr->digits + (is_signed ? 1 : 0);
    } else if (item->category != CAT_NUMERIC && item->category != CAT_NUMERIC_EDITED) {
        *attr = group_attr();
        attr->type = COB_TYPE_ALPHANUMERIC;
    } else if (attr->type == COB_TYPE_NUMERIC_FLOAT || attr->type == COB_TYPE_NUMERIC_DOUBLE) {
        error_at(item->loc, "'%s': a COMP-1 or COMP-2 item is not shown on the screen", item->name ? item->name : "FILLER");
    }
    if (attr->type == COB_TYPE_NUMERIC_DISPLAY && attr->scale > 0 && attr->scale <= attr->digits) {
        /* An implied point shows: the field is edited with a point, so that
         * what is typed reads back with its decimals. */
        bool is_signed = attr->flags & COB_FLAG_SIGNED;
        int integer = attr->digits - attr->scale;
        char *picture = xmalloc((size_t)attr->digits + 3);
        size_t n = 0;
        if (is_signed)
            picture[n++] = '-';
        for (int i = 0; i < integer; i++)
            picture[n++] = '9';
        picture[n++] = '.';
        for (int i = 0; i < attr->scale; i++)
            picture[n++] = '9';
        picture[n] = '\0';
        attr->type = COB_TYPE_NUMERIC_EDITED;
        attr->flags &= COB_FLAG_SIGNED | COB_FLAG_DECIMAL_COMMA;
        attr->picture = picture;
        *length = (int)n;
    }
}

static anvil_value_t *entry_value(const entry *e)
{
    anvil_value_t *members[ENTRY_MEMBERS];
    for (int i = 0; i < ENTRY_MEMBERS; i++)
        members[i] = i <= ENTRY_TO ? cg_null() : cg_i32(0);
    const screen_info *info = e->info;
    if (e->text) {
        members[ENTRY_TEXT] = cg_byte_pointer(cg_bytes((const unsigned char *)e->text->bytes, e->text->length, false));
    }
    if (e->has_attr)
        members[ENTRY_ATTR] = cg_byte_pointer(cg_attr(&e->attr));
    members[ENTRY_KIND] = cg_i32(e->kind);
    members[ENTRY_PARENT] = cg_i32(e->parent);
    members[ENTRY_FLAGS] = cg_i32(e->flags);
    members[ENTRY_LINE] = cg_i32(info ? constant_of(info->line, 0) : 0);
    members[ENTRY_COLUMN] = cg_i32(info ? constant_of(info->column, 0) : 0);
    members[ENTRY_FOREGROUND] = cg_i32(info ? constant_of(info->foreground, -1) : -1);
    members[ENTRY_BACKGROUND] = cg_i32(info ? constant_of(info->background, -1) : -1);
    members[ENTRY_LENGTH] = cg_i32(e->length);
    members[ENTRY_PROMPT] = cg_i32(info ? info->prompt : 0);
    return anvil_const_struct(cg.ctx, entry_type(), members, ENTRY_MEMBERS);
}

/* A table: its global and entry count. */
typedef struct entry_table {
    anvil_value_t *global;
    int count;
} entry_table;

static anvil_value_t *member(entry_table t, int index, int which)
{
    anvil_value_t *indices[] = { cg_i32(0), cg_i32(index) };
    anvil_type_t *array = anvil_type_array(cg.ctx, entry_type(), (size_t)t.count);
    anvil_value_t *at = anvil_build_gep(cg.ctx, array, t.global, indices, 2, "entry");
    return anvil_build_struct_gep(cg.ctx, entry_type(), at, (unsigned)which, "member");
}

/* What the statement stores into entry `index` before the call. */
static void fill_entry(entry_table t, int index, const entry *e)
{
    if (e->from)
        cg_store(cg_byte_pointer(cg_ref_field(e->from)), member(t, index, ENTRY_FROM));
    if (e->to)
        cg_store(e->to == e->from ? cg_load(cg.ptr, member(t, index, ENTRY_FROM), "from") : cg_byte_pointer(cg_ref_field(e->to)),
                 member(t, index, ENTRY_TO));
    const screen_info *info = e->info;
    if (!info)
        return;
    const expr *values[] = { info->line, info->column, info->foreground, info->background };
    const int members[] = { ENTRY_LINE, ENTRY_COLUMN, ENTRY_FOREGROUND, ENTRY_BACKGROUND };
    for (size_t i = 0; i < sizeof values / sizeof values[0]; i++)
        if (!is_constant(values[i]))
            cg_store(anvil_build_trunc(cg.ctx, cg_integer(values[i]), cg.i32, "value"), member(t, index, members[i]));
}

static anvil_value_t *table_global(const char *prefix, const entry *entries, int count)
{
    anvil_value_t **values = xcalloc((size_t)(count ? count : 1), sizeof *values);
    for (int i = 0; i < count; i++)
        values[i] = entry_value(&entries[i]);
    anvil_type_t *array = anvil_type_array(cg.ctx, entry_type(), (size_t)count);
    char *name = cg_symbol(prefix);
    anvil_value_t *global = anvil_module_add_global(cg.module, name, array, ANVIL_LINK_INTERNAL);
    free(name);
    anvil_global_set_initializer(global, anvil_const_array(cg.ctx, entry_type(), values, (size_t)count));
    free(values);
    return global;
}

/* A literal operand's text: a numeric literal as written. */
static const literal *literal_text(const literal *lit)
{
    if (lit->kind != LIT_NUMERIC)
        return lit;
    literal *text = xcalloc(1, sizeof *text);
    text->kind = LIT_ALPHANUMERIC;
    text->bytes = lit->text;
    text->length = strlen(lit->text);
    return text;
}

static void entry_items(data_item *item, vec *out)
{
    if (item->level == 88 || item->level == 66)
        return;
    if (item->occurs_max)
        error_at(item->loc, "'%s': OCCURS in the SCREEN SECTION is not supported", item->name ? item->name : "FILLER");
    vec_push(out, item);
    for (data_item *child = item->first_child; child; child = child->next_sibling)
        entry_items(child, out);
}

static entry screen_entry(data_item *item, int parent)
{
    const screen_info *info = item->screen;
    entry e = { COB_SCREEN_GROUP, parent, NULL, { 0 }, false, 0, NULL, NULL, info, info->flags };
    if (item->justified)
        e.flags |= COB_SCREEN_JUSTIFIED;
    if (item->blank_zero)
        e.flags |= COB_SCREEN_BLANK_ZERO;
    if (item->first_child)
        return e;
    if (info->from && info->from->kind == REF_LITERAL && !info->to) {
        e.kind = COB_SCREEN_LITERAL;
        e.text = literal_text(&info->from->lit);
    } else if (info->from || info->to || item->picture_text) {
        e.kind = COB_SCREEN_FIELD;
        field_attr(item, &e.attr, &e.length);
        e.has_attr = true;
        e.from = info->from;
        e.to = info->to;
        if (e.length > COB_SCREEN_FIELD_MAX)
            error_at(item->loc, "'%s' is longer than a screen field (%d bytes)", item->name ? item->name : "FILLER", COB_SCREEN_FIELD_MAX);
    } else if (item->has_value) {
        e.kind = COB_SCREEN_LITERAL;
        e.text = literal_text(&item->value);
    }
    if (e.text)
        e.length = (int)e.text->length;
    return e;
}

/* The clauses a screen item takes from the groups that contain it (a DISPLAY or ACCEPT of an item inside a screen):
 * the inherited flags, and the colors and PROMPT it does not give itself; NULL when it takes nothing. */
static screen_info *inherited_info(const data_item *screen)
{
    const screen_info *own = screen->screen;
    screen_info *merged = NULL;
    for (const data_item *up = screen->parent; up && up->screen; up = up->parent) {
        const screen_info *group = up->screen;
        if (!merged) {
            merged = xmalloc(sizeof *merged);
            *merged = *own;
        }
        merged->flags |= group->flags & COB_SCREEN_INHERITED;
        if (!merged->foreground)
            merged->foreground = group->foreground;
        if (!merged->background)
            merged->background = group->background;
        if (!(merged->flags & COB_SCREEN_PROMPT) && (group->flags & COB_SCREEN_PROMPT)) {
            merged->flags |= COB_SCREEN_PROMPT;
            merged->prompt = group->prompt;
        }
    }
    return merged;
}

/* The entries of a screen item and the items it contains, in order; *merged the clauses the item takes from its
 * groups (to free), or NULL. */
static entry *screen_entries(data_item *screen, vec *items, screen_info **merged)
{
    entry_items(screen, items);
    entry *entries = xcalloc(items->count ? items->count : 1, sizeof *entries);
    *merged = inherited_info(screen);
    for (size_t i = 0; i < items->count; i++) {
        data_item *item = VEC_AT(*items, i);
        int parent = -1;
        for (size_t p = 0; p < i; p++)
            if (VEC_AT(*items, p) == item->parent)
                parent = (int)p;
        entries[i] = screen_entry(item, parent);
        if (i == 0 && *merged) {
            entries[0].info = *merged;
            entries[0].flags |= (*merged)->flags;
        }
    }
    return entries;
}

/* The table of a screen item, filled for the statement: its entry count. */
static int screen_table(data_item *screen, anvil_value_t **table)
{
    vec items = { 0 };
    screen_info *merged;
    entry *entries = screen_entries(screen, &items, &merged);
    int count = (int)items.count;
    if (!screen->screen_table) {
        screen->screen_table = table_global("screen", entries, count);
    }
    entry_table t = { screen->screen_table, count };
    for (int i = 0; i < count; i++)
        fill_entry(t, i, &entries[i]);
    free(entries);
    free(merged);
    free(items.items);
    *table = screen->screen_table;
    return count;
}

/* The line and column (i32, 0 when not given) of an AT phrase. */
static void at_position(const screen_info *info, anvil_value_t **line, anvil_value_t **column)
{
    *line = cg_i32(0);
    *column = cg_i32(0);
    if (!info)
        return;
    if (info->position) {
        const expr *p = info->position;
        int digits = p->kind == EXPR_OPERAND && p->operand->kind == REF_ITEM && p->operand->item ? p->operand->item->digits
                     : p->kind == EXPR_OPERAND && p->operand->kind == REF_LITERAL ? (int)strlen(p->operand->lit.text)
                     : SHORT_POSITION_DIGITS;
        anvil_value_t *unit = cg_i64(digits > SHORT_POSITION_DIGITS ? LONG_POSITION : SHORT_POSITION);
        anvil_value_t *value = cg_integer(p);
        *line = anvil_build_trunc(cg.ctx, anvil_build_sdiv(cg.ctx, value, unit, "line"), cg.i32, "line");
        *column = anvil_build_trunc(cg.ctx, anvil_build_smod(cg.ctx, value, unit, "column"), cg.i32, "column");
        return;
    }
    if (info->line)
        *line = anvil_build_trunc(cg.ctx, cg_integer(info->line), cg.i32, "line");
    if (info->column)
        *column = anvil_build_trunc(cg.ctx, cg_integer(info->column), cg.i32, "column");
}

/* An extended operand's entry: a literal, or a field showing an item (and
 * for ACCEPT storing into it); its place and attributes from its phrases
 * (AT gives the place of the first). */
static entry operand_entry(const ref *r, const screen_info *info, bool accept)
{
    entry e = { COB_SCREEN_LITERAL, -1, NULL, { 0 }, false, 0, NULL, NULL, info, info ? info->flags : 0 };
    if (r && r->kind == REF_LITERAL) {
        e.text = literal_text(&r->lit);
        e.length = (int)e.text->length;
        return e;
    }
    e.kind = COB_SCREEN_FIELD;
    e.has_attr = true;
    if (r && r->item)
        field_attr(r->item, &e.attr, &e.length);
    if (r && r->item && r->refmod_start) {
        e.attr = group_attr();
        e.attr.type = COB_TYPE_ALPHANUMERIC;
        e.length = r->item->size;
        error_at(r->loc, "a reference-modified item is not shown on the screen");
    }
    e.from = !accept || (info && info->update) ? r : NULL;
    e.to = accept ? r : NULL;
    if (e.length > COB_SCREEN_FIELD_MAX)
        error_at(r->loc, "the item is longer than a screen field (%d bytes)", COB_SCREEN_FIELD_MAX);
    return e;
}

/* The table of an extended DISPLAY's operands from `first` to `last`, or of
 * an ACCEPT's item. */
static anvil_value_t *operand_table(vec *operands, vec *screens, size_t first, size_t last, bool accept)
{
    int count = (int)(last - first);
    entry *entries = xcalloc((size_t)count, sizeof *entries);
    for (int i = 0; i < count; i++) {
        const screen_info *info = VEC_AT(*screens, first + (size_t)i);
        entries[i] = operand_entry(VEC_AT(*operands, first + (size_t)i), info, accept);
    }
    entry_table t = { table_global("display", entries, count), count };
    for (int i = 0; i < count; i++)
        fill_entry(t, i, &entries[i]);
    free(entries);
    return t.global;
}

void screen_display_statement(stmt *s)
{
    vec *operands = &s->u.display.operands;
    vec *screens = &s->u.display.screens;
    for (size_t i = 0; i < operands->count;) {
        ref *r = VEC_AT(*operands, i);
        screen_info *info = VEC_AT(*screens, i);
        anvil_value_t *line;
        anvil_value_t *column;
        at_position(info, &line, &column);
        anvil_value_t *table;
        int count;
        if (r->kind == REF_ITEM && r->item && r->item->section == SECTION_SCREEN) {
            count = screen_table(r->item, &table);
            i++;
        } else {
            size_t last = i + 1;
            while (last < operands->count) {
                ref *next = VEC_AT(*operands, last);
                screen_info *next_info = VEC_AT(*screens, last);
                /* A screen, an AT or an absolute LINE or COLUMN places what follows anew. */
                bool absolute = (next_info->line && !(next_info->flags & COB_SCREEN_LINE_PLUS)) ||
                                (next_info->column && !(next_info->flags & COB_SCREEN_COLUMN_PLUS));
                if ((next->kind == REF_ITEM && next->item && next->item->section == SECTION_SCREEN) || next_info->position || absolute)
                    break;
                last++;
            }
            table = operand_table(operands, screens, i, last, false);
            count = (int)(last - i);
            if (!info->position && (info->line || info->column)) {
                line = cg_i32(0);
                column = cg_i32(0);
            }
            i = last;
        }
        anvil_value_t *args[] = { cg_byte_pointer(table), cg_i32(count), line, column };
        rt_call(RT_SCREEN_DISPLAY, args, 4);
    }
    /* A DISPLAY on the screen has no exception: NOT ON EXCEPTION. */
    cg_phrase(s, anvil_const_i1(cg.ctx, false), NULL);
}

/* The TIMEOUT of an ACCEPT in milliseconds (i32), -1 for none. */
static anvil_value_t *timeout_of(const screen_info *info)
{
    if (!info || !info->timeout)
        return cg_i32(-1);
    /* A time past the i32 milliseconds is as long as the longest (never "no limit"); a negative one is none. */
    int64_t unit = info->timeout_hundredths ? COB_TIMEOUT_MS_PER_HUNDREDTH : COB_TIMEOUT_MS_PER_SECOND;
    anvil_value_t *value = cg_integer(info->timeout);
    anvil_value_t *most = cg_i64(INT32_MAX / unit);
    value = anvil_build_select(cg.ctx, anvil_build_cmp_gt(cg.ctx, value, most, "long"), most, value, "bounded");
    value = anvil_build_select(cg.ctx, anvil_build_cmp_lt(cg.ctx, value, cg_i64(0), "negative"), cg_i64(0), value, "bounded");
    value = anvil_build_mul(cg.ctx, value, cg_i64(unit), "milliseconds");
    return anvil_build_trunc(cg.ctx, value, cg.i32, "timeout");
}

/* The CRT STATUS item takes the status; ON EXCEPTION is a status that is
 * not 0 (a function key, the time out, ...). */
static void crt_status(stmt *s, anvil_value_t *status)
{
    data_item *item = cg.prog->crt_status_item;
    if (item) {
        operand op = cg_item_operand(item);
        anvil_value_t *args[] = { cg_field(&op), anvil_build_sext(cg.ctx, status, cg.i64, "status"), cg_i32(0), cg_i32(0) };
        rt_call(RT_SET_INT, args, 4);
    }
    cg_phrase(s, anvil_build_cmp_ne(cg.ctx, status, cg_i32(0), "exception"), NULL);
}

/* The CURSOR IS item as a line and a column (LLCC, or LLLCCC for six
 * digits) in two i32 slots, and back after the ACCEPT. */
static void cursor_slots(anvil_value_t **line, anvil_value_t **column, anvil_value_t **unit)
{
    data_item *item = cg.prog->cursor_item;
    *line = cg_null();
    *column = cg_null();
    if (!item)
        return;
    *unit = cg_i64(item->digits > SHORT_POSITION_DIGITS ? LONG_POSITION : SHORT_POSITION);
    *line = cg_alloca(cg.i32, "cursor_line");
    *column = cg_alloca(cg.i32, "cursor_column");
    operand op = cg_item_operand(item);
    anvil_value_t *args[] = { cg_field(&op) };
    anvil_value_t *value = rt_call(RT_GET_INT, args, 1);
    cg_store(anvil_build_trunc(cg.ctx, anvil_build_sdiv(cg.ctx, value, *unit, "line"), cg.i32, "line"), *line);
    cg_store(anvil_build_trunc(cg.ctx, anvil_build_smod(cg.ctx, value, *unit, "column"), cg.i32, "column"), *column);
}

static void cursor_back(anvil_value_t *line, anvil_value_t *column, anvil_value_t *unit)
{
    data_item *item = cg.prog->cursor_item;
    if (!item)
        return;
    anvil_value_t *l = anvil_build_sext(cg.ctx, cg_load(cg.i32, line, "line"), cg.i64, "line");
    anvil_value_t *c = anvil_build_sext(cg.ctx, cg_load(cg.i32, column, "column"), cg.i64, "column");
    anvil_value_t *value = anvil_build_add(cg.ctx, anvil_build_mul(cg.ctx, l, unit, "lines"), c, "cursor");
    operand op = cg_item_operand(item);
    anvil_value_t *args[] = { cg_field(&op), value, cg_i32(0), cg_i32(0) };
    rt_call(RT_SET_INT, args, 4);
}

void screen_accept_statement(stmt *s)
{
    const ref *target = s->u.accept.target;
    screen_info *info = s->u.accept.screen;
    if (!info) {
        /* ACCEPT ... FROM LINES, COLUMNS, ESCAPE KEY. */
        runtime_function function = s->u.accept.source == ACCEPT_LINES ? RT_SCREEN_LINES
                                    : s->u.accept.source == ACCEPT_COLUMNS ? RT_SCREEN_COLUMNS
                                    : RT_SCREEN_STATUS;
        anvil_value_t *value = rt_call(function, NULL, 0);
        anvil_value_t *args[] = { cg_ref_field(target), anvil_build_sext(cg.ctx, value, cg.i64, "value"), cg_i32(0), cg_i32(0) };
        rt_call(RT_SET_INT, args, 4);
        cg_phrase(s, anvil_const_i1(cg.ctx, false), NULL);
        return;
    }
    if (!target) {
        anvil_value_t *args[] = { timeout_of(info) };
        crt_status(s, rt_call(RT_SCREEN_KEY, args, 1));
        return;
    }
    anvil_value_t *line;
    anvil_value_t *column;
    at_position(info, &line, &column);
    anvil_value_t *table;
    int count;
    if (target->kind == REF_ITEM && target->item && target->item->section == SECTION_SCREEN) {
        count = screen_table(target->item, &table);
    } else {
        vec operands = { 0 };
        vec screens = { 0 };
        vec_push(&operands, (void *)target);
        vec_push(&screens, info);
        table = operand_table(&operands, &screens, 0, 1, true);
        count = 1;
        if (!info->position && (info->line || info->column)) {
            line = cg_i32(0);
            column = cg_i32(0);
        }
        free(operands.items);
        free(screens.items);
    }
    anvil_value_t *cursor_line;
    anvil_value_t *cursor_column;
    anvil_value_t *unit = NULL;
    cursor_slots(&cursor_line, &cursor_column, &unit);
    anvil_value_t *args[] = { cg_byte_pointer(table), cg_i32(count), line, column, timeout_of(info), cursor_line, cursor_column };
    anvil_value_t *status = rt_call(RT_SCREEN_ACCEPT, args, 7);
    cursor_back(cursor_line, cursor_column, unit);
    crt_status(s, status);
}
