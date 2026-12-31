/* Names and storage: the symbol table and qualified names, the layout of
 * records (category, size and offset of every item, REDEFINES, OCCURS,
 * RENAMES, SYNCHRONIZED) and their initial images. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>

enum { SYMTAB_BUCKETS = 1024, ALIGNMENT_MAX = 8 };

typedef struct entry {
    const char *name;
    data_item *item;
    file_def *file;
    struct entry *next;
} entry;

struct symtab {
    entry *buckets[SYMTAB_BUCKETS];
};

static unsigned hash(const char *name)
{
    unsigned h = 5381;
    for (const char *p = name; *p; p++)
        h = h * 33 + (unsigned char)*p;
    return h % SYMTAB_BUCKETS;
}

struct symtab *symtab_create(void)
{
    return xcalloc(1, sizeof(struct symtab));
}

void symtab_add_item(program *prog, data_item *item)
{
    if (!item->name)
        return;
    entry *e = xcalloc(1, sizeof *e);
    e->name = item->name;
    e->item = item;
    unsigned h = hash(item->name);
    /* Appended, so that candidates come in definition order. */
    entry **at = &prog->symbols->buckets[h];
    while (*at)
        at = &(*at)->next;
    *at = e;
}

void symtab_add_file(program *prog, file_def *file)
{
    entry *e = xcalloc(1, sizeof *e);
    e->name = file->name;
    e->file = file;
    unsigned h = hash(file->name);
    entry **at = &prog->symbols->buckets[h];
    while (*at)
        at = &(*at)->next;
    *at = e;
}

static data_item *container_of(const data_item *item)
{
    if (item->parent)
        return item->parent;
    if (item->level == 66 && item->record)
        return item->record;
    return NULL;
}

/* Whether the qualifiers name ancestors of `item` (or its file), in order. */
static bool qualifies(const data_item *item, const qualname *name)
{
    const data_item *at = item;
    for (size_t i = 0; i < name->qualifiers.count; i++) {
        const char *qualifier = VEC_AT(name->qualifiers, i);
        bool found = false;
        for (const data_item *up = container_of(at); up; up = container_of(up)) {
            if (up->name && strcmp(up->name, qualifier) == 0) {
                at = up;
                found = true;
                break;
            }
        }
        if (!found) {
            const data_item *record = at;
            while (container_of(record))
                record = container_of(record);
            if (record->file && strcmp(record->file->name, qualifier) == 0 && i + 1 == name->qualifiers.count)
                return true;
            return false;
        }
    }
    return true;
}

static bool is_global_item(const data_item *item)
{
    for (const data_item *up = item; up; up = container_of(up)) {
        if (up->is_global)
            return true;
        if (!container_of(up) && up->file && up->file->is_global)
            return true;
    }
    return false;
}

data_item *find_item(program *prog, const qualname *name, bool report)
{
    for (program *scope = prog; scope; scope = scope->parent) {
        data_item *found = NULL;
        int matches = 0;
        for (entry *e = scope->symbols->buckets[hash(name->name)]; e; e = e->next) {
            if (!e->item || strcmp(e->name, name->name) != 0)
                continue;
            if (scope != prog && !is_global_item(e->item))
                continue;
            if (!qualifies(e->item, name))
                continue;
            if (!found)
                found = e->item;
            matches++;
        }
        if (matches > 1) {
            if (report)
                error_at(name->loc, "'%s' is ambiguous: qualify it with OF", name->name);
            return NULL;
        }
        if (found)
            return found;
    }
    if (report)
        error_at(name->loc, "'%s' is not defined", name->name);
    return NULL;
}

data_item *resolve_item(program *prog, const qualname *name)
{
    return find_item(prog, name, true);
}

file_def *find_file(program *prog, const char *name)
{
    for (program *scope = prog; scope; scope = scope->parent)
        for (entry *e = scope->symbols->buckets[hash(name)]; e; e = e->next)
            if (e->file && strcmp(e->name, name) == 0 && (scope == prog || e->file->is_global))
                return e->file;
    return NULL;
}

int item_dimensions(const data_item *item)
{
    int dimensions = 0;
    for (const data_item *up = item; up; up = up->parent)
        if (up->occurs_max)
            dimensions++;
    return dimensions;
}

data_item *item_odo(const data_item *item)
{
    if (item->depending)
        return (data_item *)item;
    for (data_item *child = item->first_child; child; child = child->next_sibling) {
        if (child->level == 88)
            continue;
        data_item *found = item_odo(child);
        if (found)
            return found;
    }
    return NULL;
}

bool item_is_native(const data_item *item)
{
    return item->usage == USAGE_COMP5 || item->usage == USAGE_FLOAT || item->usage == USAGE_DOUBLE || item->usage == USAGE_INDEX ||
           item->usage == USAGE_POINTER;
}

static int pointer_size;

static usage inherited_usage(const data_item *item)
{
    for (const data_item *up = item; up; up = up->parent)
        if (up->usage != USAGE_NONE)
            return up->usage;
    return USAGE_DISPLAY;
}

/* A group's SIGN clause applies to its signed numeric DISPLAY items. */
static void inherit_sign(data_item *item)
{
    if (!item->is_signed)
        return;
    for (const data_item *up = item->parent; up && !item->sign_clause; up = up->parent)
        if (up->sign_clause) {
            item->sign_clause = true;
            item->sign_leading = up->sign_leading;
            item->sign_separate = up->sign_separate;
        }
}

static bool layout_elementary(data_item *item, program *prog)
{
    usage u = inherited_usage(item);
    item->usage = u;
    const char *name = item->name ? item->name : "FILLER";
    if (u == USAGE_FLOAT || u == USAGE_DOUBLE || u == USAGE_INDEX || u == USAGE_POINTER) {
        if (item->picture_text) {
            error_at(item->loc, "'%s': a %s item has no PICTURE", name,
                     u == USAGE_INDEX ? "USAGE INDEX" : u == USAGE_POINTER ? "USAGE POINTER" : "COMP-1 or COMP-2");
            return false;
        }
        item->category = u == USAGE_INDEX ? CAT_INDEX : u == USAGE_POINTER ? CAT_POINTER : CAT_NUMERIC;
        item->size = u == USAGE_FLOAT ? 4 : u == USAGE_DOUBLE ? 8 : u == USAGE_INDEX ? INDEX_SIZE : pointer_size;
        item->is_signed = u != USAGE_POINTER;
        item->digits = u == USAGE_INDEX ? INT32_DIGITS : 0;
        return true;
    }
    if (!item->picture_text) {
        if (item->section == SECTION_SCREEN) {
            item->category = CAT_ALPHANUMERIC;
            item->size = item->has_value && item->value.kind == LIT_ALPHANUMERIC ? (int)item->value.length : 0;
            return true;
        }
        error_at(item->loc, "'%s' needs a PICTURE", name);
        return false;
    }
    char message[256];
    if (!picture_parse(item->picture_text, prog->decimal_comma, prog->currency, &item->pic, message, sizeof message)) {
        error_at(item->loc, "%s", message);
        return false;
    }
    item->category = item->pic.category;
    item->digits = item->pic.digits;
    item->scale = item->pic.scale;
    item->is_signed = item->pic.is_signed;
    item->size = item->pic.size;
    if (u != USAGE_DISPLAY && item->category != CAT_NUMERIC) {
        error_at(item->loc, "'%s': this USAGE needs a numeric PICTURE", name);
        return false;
    }
    if (item->category == CAT_NUMERIC) {
        inherit_sign(item);
        if (item->sign_clause && !item->is_signed) {
            error_at(item->loc, "'%s': the SIGN clause needs an S in the PICTURE", name);
            return false;
        }
        switch (u) {
        case USAGE_BINARY:
        case USAGE_COMP5:
            item->size = cob_binary_size(item->digits);
            break;
        case USAGE_PACKED:
            item->size = item->digits / 2 + 1;
            break;
        default:
            item->size = item->digits + (item->sign_separate ? 1 : 0);
            break;
        }
    } else if (item->sign_clause) {
        error_at(item->loc, "'%s': the SIGN clause is for numeric items", name);
        return false;
    }
    if (item->justified && item->category != CAT_ALPHANUMERIC && item->category != CAT_ALPHABETIC) {
        error_at(item->loc, "'%s': JUSTIFIED is for alphanumeric items", name);
        return false;
    }
    if (item->blank_zero && item->category != CAT_NUMERIC_EDITED && !(item->category == CAT_NUMERIC && u == USAGE_DISPLAY)) {
        error_at(item->loc, "'%s': BLANK WHEN ZERO is for numeric edited items", name);
        return false;
    }
    if (item->blank_zero && item->category == CAT_NUMERIC && (item->is_signed || item->pic.scale < 0 || item->pic.scale > item->pic.digits)) {
        error_at(item->loc, "'%s': BLANK WHEN ZERO on a signed or P-scaled numeric item is not supported", name);
        return false;
    }
    if (item->blank_zero && item->category == CAT_NUMERIC) {
        /* A numeric DISPLAY item with BLANK WHEN ZERO is numeric edited. */
        item->category = CAT_NUMERIC_EDITED;
        size_t length = (size_t)item->size;
        item->pic.edited = xmalloc(length + 2);
        int at = 0;
        for (int i = 0; i < item->digits; i++) {
            if (item->scale > 0 && i == item->digits - item->scale)
                item->pic.edited[at++] = 'v';
            item->pic.edited[at++] = '9';
        }
        item->pic.edited[at] = '\0';
    }
    return true;
}

static int item_alignment(const data_item *item)
{
    if (!item->synchronized || item->category == CAT_GROUP)
        return 1;
    if (item->usage == USAGE_DISPLAY || item->usage == USAGE_PACKED)
        return 1;
    return item->size < ALIGNMENT_MAX ? item->size : ALIGNMENT_MAX;
}

static data_item *find_sibling(data_item *first, data_item *before, const char *name)
{
    data_item *found = NULL;
    for (data_item *s = first; s && s != before; s = s->next_sibling)
        if (s->name && strcmp(s->name, name) == 0 && s->level == before->level)
            found = s;
    return found;
}

/* The bytes an item takes with its occurrences. */
static int64_t extent(const data_item *item)
{
    return (int64_t)item->size * (item->occurs_max ? item->occurs_max : 1);
}

/* Whether a group's bytes up to `end` stay within ITEM_SIZE_MAX (else an error at the item that passes it). */
static bool within_size(const data_item *item, int64_t end, int64_t start)
{
    if (end - start <= ITEM_SIZE_MAX)
        return true;
    error_at(item->loc, "'%s' takes the group past %d bytes", item->name ? item->name : "FILLER", ITEM_SIZE_MAX);
    return false;
}

/* Lays out `item` at `offset`; returns its size, its alignment in *align. */
static bool layout_item(data_item *item, data_item *record, int offset, program *prog, int *align)
{
    item->record = record;
    item->offset = offset;
    *align = 1;
    if (item->occurs_max && item->level == 1)
        error_at(item->loc, "OCCURS is not allowed at level 01 or 77");
    if (item->occurs_max && item->occurs_min > item->occurs_max)
        error_at(item->loc, "OCCURS %d TO %d: the minimum is larger", item->occurs_min, item->occurs_max);
    if (!item->first_child || item->first_child->level == 88) {
        bool has_children = false;
        for (data_item *c = item->first_child; c; c = c->next_sibling)
            has_children |= c->level != 88;
        if (!has_children) {
            if (!layout_elementary(item, prog))
                return false;
            *align = item_alignment(item);
            return true;
        }
    }
    if (item->picture_text) {
        error_at(item->loc, "the group '%s' has a PICTURE", item->name ? item->name : "FILLER");
        return false;
    }
    item->category = CAT_GROUP;
    int at = offset;
    int end = offset;
    int group_align = 1;
    bool ok = true;
    for (data_item *child = item->first_child; child; child = child->next_sibling) {
        if (child->level == 88)
            continue;
        int child_align;
        if (child->redefines) {
            data_item *target = find_sibling(item->first_child, child, child->redefines->name);
            if (!target) {
                error_at(child->loc, "'%s' REDEFINES '%s', which is not the item before it at this level", child->name ? child->name : "FILLER",
                         child->redefines->name);
                ok = false;
                continue;
            }
            if (target->redefines)
                target = target->redefines;
            child->redefines = target;
            ok &= layout_item(child, record, target->offset, prog, &child_align);
            int64_t child_end = target->offset + extent(child);
            if (!within_size(child, child_end, offset)) {
                ok = false;
                break;
            }
            if (child_end > end)
                end = (int)child_end;
            if (extent(child) > extent(target))
                warning_at(child->loc, "'%s' is larger than the item it redefines", child->name ? child->name : "FILLER");
            continue;
        }
        int child_offset = at;
        ok &= layout_item(child, record, child_offset, prog, &child_align);
        if (child_align > 1 && (child_offset - record->offset) % child_align) {
            child_offset += child_align - (child_offset - record->offset) % child_align;
            layout_item(child, record, child_offset, prog, &child_align);
        }
        if (child_align > group_align)
            group_align = child_align;
        int64_t child_end = child_offset + extent(child);
        if (!within_size(child, child_end, offset)) {
            ok = false;
            break;
        }
        at = (int)child_end;
        if (at > end)
            end = at;
    }
    data_item *variable = NULL;
    for (data_item *child = item->first_child; child; child = child->next_sibling) {
        if (child->level == 88 || child->redefines)
            continue;
        if (variable) {
            error_at(child->loc, "'%s' follows a table of variable size (OCCURS DEPENDING ON ends its record)",
                     child->name ? child->name : "FILLER");
            ok = false;
            break;
        }
        if (child->depending_name || item_odo(child))
            variable = child;
    }
    item->size = end - offset;
    if (item->occurs_max && group_align > 1 && item->size % group_align)
        item->size += group_align - item->size % group_align;
    *align = group_align;
    return ok;
}

static data_item *find_in_group(data_item *group, const qualname *name)
{
    for (data_item *c = group->first_child; c; c = c->next_sibling) {
        if (c->name && strcmp(c->name, name->name) == 0)
            return c;
        data_item *found = find_in_group(c, name);
        if (found)
            return found;
    }
    return NULL;
}

static void resolve_item_names(data_item *item, program *prog)
{
    if (item->depending_name) {
        item->depending = resolve_item(prog, item->depending_name);
        if (item->depending && item->depending->category != CAT_NUMERIC)
            error_at(item->loc, "OCCURS DEPENDING ON '%s': a numeric item is needed", item->depending_name->name);
    }
    for (size_t i = 0; i < item->keys.count; i++) {
        occurs_key *key = VEC_AT(item->keys, i);
        key->item = key->name.qualifiers.count ? resolve_item(prog, &key->name) : find_in_group(item, &key->name);
        if (!key->item && !key->name.qualifiers.count) {
            if (item->name && strcmp(item->name, key->name.name) == 0)
                key->item = item;
            else
                error_at(key->name.loc, "the KEY '%s' is not part of the table '%s'", key->name.name, item->name ? item->name : "FILLER");
        }
    }
    for (data_item *c = item->first_child; c; c = c->next_sibling)
        if (c->level != 88)
            resolve_item_names(c, prog);
}

static void check_conditions(data_item *item)
{
    for (data_item *c = item->first_child; c; c = c->next_sibling) {
        if (c->level == 88) {
            c->record = item->record;
            c->category = item->category;
            continue;
        }
        check_conditions(c);
    }
}

static bool layout_renames(data_item *item, program *prog)
{
    data_item *from = resolve_item(prog, item->renames_from);
    data_item *thru = item->renames_thru ? resolve_item(prog, item->renames_thru) : NULL;
    if (!from || (item->renames_thru && !thru))
        return false;
    if (from->record != item->record || (thru && thru->record != item->record)) {
        error_at(item->loc, "RENAMES names items of the record before it");
        return false;
    }
    if (item_dimensions(from) || (thru && item_dimensions(thru))) {
        error_at(item->loc, "RENAMES of a table item");
        return false;
    }
    item->offset = from->offset;
    if (thru) {
        int end = thru->offset + thru->size;
        if (end <= from->offset) {
            error_at(item->loc, "RENAMES THRU an item before the first");
            return false;
        }
        item->size = end - from->offset;
        item->category = CAT_GROUP;
    } else {
        item->size = from->size;
        item->category = from->category;
        item->pic = from->pic;
        item->usage = from->usage;
        item->digits = from->digits;
        item->scale = from->scale;
        item->is_signed = from->is_signed;
        item->sign_leading = from->sign_leading;
        item->sign_separate = from->sign_separate;
        item->justified = from->justified;
        item->first_child = from->category == CAT_GROUP ? from->first_child : NULL;
    }
    return true;
}

static void warn_external(program *prog)
{
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        if (record->is_external)
            warning_at(record->loc, "EXTERNAL is not supported: '%s' is the program's own", record->name ? record->name : "FILLER");
    }
    for (size_t i = 0; i < prog->files.count; i++) {
        file_def *f = VEC_AT(prog->files, i);
        if (f->is_external)
            warning_at(f->loc, "EXTERNAL is not supported: file '%s' is the program's own", f->name);
    }
}

bool layout_program(program *prog)
{
    warn_external(prog);
    pointer_size = (int)anvil_arch_get_info(cobcy_options.arch)->ptr_size;
    bool ok = true;
    if (prog->return_code) {
        int align;
        layout_item(prog->return_code, prog->return_code, 0, prog, &align);
    }
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        if (record->level == 66)
            continue;
        int align;
        record->offset = 0;
        ok &= layout_item(record, record, 0, prog, &align);
        record->storage_size = record->size;
        if (record->redefines) {
            data_item *target = NULL;
            for (size_t j = 0; j < i; j++) {
                data_item *other = VEC_AT(prog->records, j);
                if (other->level == 1 && other->name && strcmp(other->name, record->redefines->name) == 0 && other->section == record->section)
                    target = other;
            }
            if (!target || record->file) {
                error_at(record->loc, "'%s' REDEFINES '%s', which is not a record before it", record->name ? record->name : "FILLER",
                         record->redefines->name);
                ok = false;
                record->redefines = NULL;
            } else {
                while (target->redefines)
                    target = target->redefines;
                record->redefines = target;
                if (record->size > target->storage_size)
                    target->storage_size = record->size;
            }
        }
        for (size_t k = 0; k < record->index_names.count; k++) {
            data_item *index = VEC_AT(record->index_names, k);
            layout_item(index, index, 0, prog, &align);
        }
    }
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        if (record->level == 66) {
            ok &= layout_renames(record, prog);
            continue;
        }
        resolve_item_names(record, prog);
        check_conditions(record);
    }
    /* Index names of nested tables. */
    for (size_t i = 0; i < prog->records.count; i++) {
        data_item *record = VEC_AT(prog->records, i);
        vec stack = { 0 };
        vec_push(&stack, record);
        while (stack.count) {
            data_item *item = stack.items[--stack.count];
            if (item != record)
                for (size_t k = 0; k < item->index_names.count; k++) {
                    int align;
                    layout_item(VEC_AT(item->index_names, k), VEC_AT(item->index_names, k), 0, prog, &align);
                }
            for (data_item *c = item->first_child; c; c = c->next_sibling)
                if (c->level != 88)
                    vec_push(&stack, c);
        }
        free(stack.items);
    }
    for (size_t i = 0; i < prog->files.count; i++) {
        file_def *f = VEC_AT(prog->files, i);
        int largest = 0;
        int smallest = 0;
        for (size_t r = 0; r < f->records.count; r++) {
            data_item *record = VEC_AT(f->records, r);
            if (record->size > largest)
                largest = record->size;
            if (!smallest || record->size < smallest)
                smallest = record->size;
            if (item_odo(record)) {
                data_item *odo = item_odo(record);
                int fixed = odo->offset + odo->size * odo->occurs_min;
                if (fixed < smallest)
                    smallest = fixed;
            }
        }
        if (f->record_max > largest)
            largest = f->record_max;
        f->record_size = largest;
        if (!f->record_min || f->record_min > smallest)
            f->record_min = f->record_varying || f->records.count > 1 || smallest < largest ? smallest : largest;
        if (f->record_varying && f->record_min > smallest)
            f->record_min = smallest;
    }
    return ok;
}

cob_attr group_attr(void)
{
    cob_attr attr = { COB_TYPE_GROUP, 0, 0, 0, '$', NULL };
    return attr;
}

void item_attr(const data_item *item, cob_attr *attr)
{
    memset(attr, 0, sizeof *attr);
    attr->currency = (uint8_t)item->program->currency;
    if (item->program->decimal_comma)
        attr->flags |= COB_FLAG_DECIMAL_COMMA;
    switch (item->category) {
    case CAT_GROUP:
        attr->type = COB_TYPE_GROUP;
        return;
    case CAT_ALPHABETIC:
        attr->type = COB_TYPE_ALPHABETIC;
        break;
    case CAT_ALPHANUMERIC:
    case CAT_NONE:
        attr->type = COB_TYPE_ALPHANUMERIC;
        break;
    case CAT_ALPHANUMERIC_EDITED:
        attr->type = COB_TYPE_ALPHANUMERIC_EDITED;
        attr->picture = item->pic.edited;
        break;
    case CAT_NUMERIC_EDITED:
        attr->type = COB_TYPE_NUMERIC_EDITED;
        attr->picture = item->pic.edited;
        attr->digits = (uint8_t)item->digits;
        attr->scale = (int8_t)item->scale;
        if (item->blank_zero)
            attr->flags |= COB_FLAG_BLANK_ZERO;
        if (item->is_signed)
            attr->flags |= COB_FLAG_SIGNED;
        return;
    case CAT_INDEX:
        attr->type = COB_TYPE_NUMERIC_COMP5;
        attr->digits = INT32_DIGITS;
        attr->flags |= COB_FLAG_SIGNED;
        return;
    case CAT_POINTER:
        attr->type = COB_TYPE_POINTER;
        return;
    case CAT_NUMERIC:
        switch (item->usage) {
        case USAGE_BINARY:
            attr->type = COB_TYPE_NUMERIC_BINARY;
            break;
        case USAGE_COMP5:
            attr->type = COB_TYPE_NUMERIC_COMP5;
            break;
        case USAGE_PACKED:
            attr->type = COB_TYPE_NUMERIC_PACKED;
            break;
        case USAGE_FLOAT:
            attr->type = COB_TYPE_NUMERIC_FLOAT;
            break;
        case USAGE_DOUBLE:
            attr->type = COB_TYPE_NUMERIC_DOUBLE;
            break;
        default:
            attr->type = COB_TYPE_NUMERIC_DISPLAY;
            break;
        }
        attr->digits = (uint8_t)item->digits;
        attr->scale = (int8_t)item->scale;
        if (item->is_signed)
            attr->flags |= COB_FLAG_SIGNED;
        if (item->sign_leading)
            attr->flags |= COB_FLAG_SIGN_LEADING;
        if (item->sign_separate)
            attr->flags |= COB_FLAG_SIGN_SEPARATE;
        return;
    }
    if (item->justified)
        attr->flags |= COB_FLAG_JUSTIFIED;
}

void literal_attr(const literal *lit, cob_attr *attr, unsigned char **data, int32_t *size)
{
    memset(attr, 0, sizeof *attr);
    attr->currency = '$';
    if (lit->kind == LIT_FIGURATIVE || lit->all) {
        attr->type = COB_TYPE_ALL;
        if (lit->figurative == FIG_ZERO)
            attr->flags |= COB_FLAG_ZERO;
        *data = (unsigned char *)lit->bytes;
        *size = (int32_t)lit->length;
        return;
    }
    if (lit->kind == LIT_ALPHANUMERIC) {
        attr->type = COB_TYPE_ALPHANUMERIC;
        *data = (unsigned char *)lit->bytes;
        *size = (int32_t)lit->length;
        return;
    }
    attr->type = COB_TYPE_NUMERIC_DISPLAY;
    attr->digits = (uint8_t)lit->digits;
    attr->scale = (int8_t)lit->scale;
    /* An unsigned literal is its digits (what a group or alphanumeric
     * receiver takes); a negative one has a separate leading sign. */
    if (!lit->negative) {
        *data = (unsigned char *)lit->bytes;
        *size = (int32_t)lit->length;
        return;
    }
    attr->flags = COB_FLAG_SIGNED | COB_FLAG_SIGN_LEADING | COB_FLAG_SIGN_SEPARATE;
    unsigned char *bytes = xmalloc(lit->length + 2);
    bytes[0] = '-';
    memcpy(bytes + 1, lit->bytes, lit->length);
    *data = bytes;
    *size = (int32_t)lit->length + 1;
}

void literal_data_release(const literal *lit, unsigned char *data)
{
    if (data != (unsigned char *)lit->bytes)
        free(data);
}

static bool host_big_endian(void)
{
    const uint16_t probe = 1;
    return *(const unsigned char *)&probe == 0;
}

void target_integer(uint64_t value, int size, bool big_endian, unsigned char *out)
{
    for (int b = 0; b < size; b++)
        out[b] = (unsigned char)(value >> (big_endian ? 8 * (size - 1 - b) : 8 * b));
}

static void swap_bytes(unsigned char *bytes, int size)
{
    for (int i = 0; i < size / 2; i++) {
        unsigned char t = bytes[i];
        bytes[i] = bytes[size - 1 - i];
        bytes[size - 1 - i] = t;
    }
}

bool encode_value(const data_item *item, const literal *lit, unsigned char *out, anvil_ctx_t *target)
{
    bool big_endian = anvil_ctx_get_arch_info(target)->endian == ANVIL_ENDIAN_BIG;
    /* An initial value is not justified, edited or blanked: an alphanumeric
     * literal is placed as it is, left-justified. */
    cob_attr target_attr;
    item_attr(item, &target_attr);
    target_attr.flags &= (uint8_t)~(COB_FLAG_JUSTIFIED | COB_FLAG_BLANK_ZERO);
    if (lit->kind == LIT_ALPHANUMERIC && item->category != CAT_GROUP && !item_is_native(item)) {
        target_attr.type = COB_TYPE_ALPHANUMERIC;
        target_attr.picture = NULL;
    }
    bool floating = item->usage == USAGE_FLOAT || item->usage == USAGE_DOUBLE;
    /* A COMP-1 or COMP-2 value goes through a host double, rounded once to the target's format below (hexadecimal
     * floating point, say). */
    double value = 0;
    if (floating) {
        target_attr.type = COB_TYPE_NUMERIC_DOUBLE;
        target_attr.flags |= COB_FLAG_SIGNED;
    }
    cob_field field = { floating ? (unsigned char *)&value : out, &target_attr, floating ? (int32_t)sizeof value : item->size };
    cob_attr source_attr;
    unsigned char *data;
    int32_t size;
    literal_attr(lit, &source_attr, &data, &size);
    cob_field source = { data, &source_attr, size };
    cob_move(&source, &field);
    literal_data_release(lit, data);
    if (floating) {
        /* A value past the format's range (HFP's ends near 7.2e75) is its largest magnitude of the sign. */
        if (!anvil_ctx_float_fits(target, value, (size_t)item->size))
            warning_at(item->loc, "'%s': the value %g exceeds the range of this target's floating point", item->name ? item->name : "FILLER", value);
        if (anvil_ctx_encode_float(target, value, (size_t)item->size, out) != ANVIL_OK) {
            error_at(item->loc, "'%s': %s", item->name ? item->name : "FILLER", anvil_ctx_get_error(target));
            return false;
        }
        return true;
    }
    if (item_is_native(item) && item->category != CAT_GROUP && big_endian != host_big_endian())
        swap_bytes(out, item->size);
    return true;
}

literal initial_fill(const data_item *item)
{
    bool spaces = item->category == CAT_ALPHANUMERIC || item->category == CAT_ALPHABETIC || item->category == CAT_ALPHANUMERIC_EDITED;
    return figurative_literal(spaces ? FIG_SPACE : FIG_ZERO, item->loc);
}

static void initialize_item(const data_item *item, unsigned char *image, int base, anvil_ctx_t *target, bool parent_valued)
{
    unsigned char *at = image + base;
    int occurrences = item->occurs_max ? item->occurs_max : 1;
    bool valued = parent_valued;
    if (item->category == CAT_GROUP) {
        if (item->has_value && !parent_valued) {
            cob_attr attr = group_attr();
            cob_field target = { at, &attr, item->size };
            cob_attr source_attr;
            unsigned char *data;
            int32_t size;
            literal_attr(&item->value, &source_attr, &data, &size);
            cob_field source = { data, &source_attr, size };
            cob_move(&source, &target);
            literal_data_release(&item->value, data);
            valued = true;
        }
        for (data_item *c = item->first_child; c; c = c->next_sibling) {
            if (c->level == 88 || c->redefines)
                continue;
            initialize_item(c, image, base + (c->offset - item->offset), target, valued);
        }
    } else if (!parent_valued) {
        if (item->has_value)
            encode_value(item, &item->value, at, target);
        else {
            literal fill = initial_fill(item);
            if (item->category == CAT_POINTER || item->category == CAT_INDEX)
                memset(at, 0, (size_t)item->size);
            else
                encode_value(item, &fill, at, target);
        }
    }
    /* The other occurrences repeat the first, unless a group VALUE set them. */
    for (int i = 1; i < occurrences && !parent_valued; i++)
        memcpy(at + i * item->size, at, (size_t)item->size);
}

unsigned char *record_image(const data_item *record, anvil_ctx_t *target)
{
    unsigned char *image = xcalloc((size_t)record->size + 1, 1);
    if (record->section == SECTION_FILE) {
        memset(image, ' ', (size_t)record->size);
        return image;
    }
    initialize_item(record, image, 0, target, false);
    return image;
}

static bool corresponding_candidate(const data_item *item)
{
    return item->name && item->level != 88 && item->level != 66 && !item->redefines && !item->occurs_max && item->category != CAT_INDEX;
}

void corresponding_pairs(data_item *source, data_item *target, bool numeric_only, vec *sources, vec *targets)
{
    for (data_item *s = source->first_child; s; s = s->next_sibling) {
        if (!corresponding_candidate(s))
            continue;
        for (data_item *t = target->first_child; t; t = t->next_sibling) {
            if (!corresponding_candidate(t) || strcmp(s->name, t->name) != 0)
                continue;
            bool s_group = s->category == CAT_GROUP;
            bool t_group = t->category == CAT_GROUP;
            if (s_group && t_group)
                corresponding_pairs(s, t, numeric_only, sources, targets);
            else if (numeric_only ? (s->category == CAT_NUMERIC && (t->category == CAT_NUMERIC || t->category == CAT_NUMERIC_EDITED))
                                  : (!s_group || !t_group)) {
                vec_push(sources, s);
                vec_push(targets, t);
            }
        }
    }
}
