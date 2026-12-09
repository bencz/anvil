/* COBOL's relative and indexed files over dBASE III tables and Clipper's NTX indexes (docs/FILES.md): OPEN and CLOSE,
 * READ, START, WRITE, REWRITE and DELETE, with the FILE STATUS of ISO 1989:1985.
 *
 * A record is a table record: each elementary item a field, alphanumeric, binary and packed items as their bytes (C),
 * DISPLAY numeric items as Clipper writes a number (N, Str() text), so that xBase programs read them.  A key is an
 * index entry: an alphanumeric key its bytes, a numeric key Clipper's key of its number, so that the bytes compare as
 * COBOL compares the keys.  DELETE sets the record's deletion flag (Clipper's) and removes its index entries; a deleted
 * record of a relative file is an empty slot.  Each operation that changes the file writes the table and the index
 * pages it changed before it returns. */
#include "rdd_internal.h"

enum position_kind {
    /* After OPEN: NEXT reads the first record, PREVIOUS finds none. */
    POSITION_FIRST,
    /* On the record read last: NEXT and PREVIOUS read the records after and before it. */
    POSITION_ON,
    /* On the record START found: the next READ reads it, either way. */
    POSITION_AT,
    /* Where a record that went was (enum gap_kind): NEXT reads the record that followed it, or a record of its key
     * written since, PREVIOUS the record before it. */
    POSITION_GAP,
    /* Undefined: after AT END, or a READ or START that found no record (a sequential READ is then 46). */
    POSITION_NONE
};

/* What a gap is anchored to: equal keys keep the order they were written in, a new one going after them all, so a
 * record that went is placed by the records of its key around it. */
enum gap_kind {
    /* Before the next record of its key (position_record, position_key). */
    GAP_BEFORE,
    /* After the record of its key before it, which was the last of the key. */
    GAP_AFTER,
    /* Before the key (position_key): no record of it was left. */
    GAP_KEY
};

/* The name of the field of a record's length. */
static const char LENGTH_NAME[] = "REC-LENGTH";

enum {
    /* The first column of a numeric field: a blank before the number Str() writes, or this mark before the item's
     * bytes when they are no number that reads back as the same bytes (a record area holds any bytes). */
    RAW_MARK = '~',
    NAME_LENGTH = COB_DBF_FIELD_NAME - 1,
    /* Room for the digits and ".ntx" an index name adds to the table's. */
    INDEX_SUFFIX = 16,
    ALIGN = 16
};

typedef struct field_map {
    uint32_t table_offset;
    uint32_t table_length;
    bool numeric;
    /* A numeric field of an item with the first column (RAW_MARK); a table xBase wrote, or cobcy before the column,
     * has numbers only, in Str()'s width. */
    bool first_column;
    char name[COB_DBF_FIELD_NAME];
} field_map;

typedef struct key_map {
    uint32_t length;
    uint32_t decimals;
    bool numeric;
    bool unique;
    /* The key of the record written, and of the record it replaces. */
    unsigned char *new_key;
    unsigned char *old_key;
    char *index_name;
    cob_rdd_ntx *ntx;
} key_map;

struct cob_rdd_file {
    const cob_rdd_desc *desc;
    cob_rdd_file *next_open;
    /* The table's identity (cob_os_file_id), when it has one: no other OPEN takes the same table. */
    bool identified;
    uint64_t device;
    uint64_t inode;
    int32_t mode;
    /* The table's fields: the description's, and for records of varying length (record_min below record_max) one
     * more, last, holding each record's length. */
    int32_t table_fields;
    /* The length of the record prepared for a WRITE or REWRITE, and of the record a READ returned. */
    int32_t written_length;
    int32_t read_length;
    /* An OPTIONAL file opened for INPUT that does not exist: no record. */
    bool absent;
    bool indexed;
    bool sequential;
    uint32_t table_length;
    cob_rdd_dbf dbf;
    field_map *fields;
    key_map *keys;
    unsigned char *table_record;
    /* The change the operation in progress makes to the table (TABLE_*), the number of its record and, for a REWRITE,
     * the record's bytes before it: what undo_table puts back when the operation fails. */
    int32_t change;
    uint32_t change_number;
    unsigned char *undo_record;
    /* The record written, filled with spaces to its full length and its numbers as the table keeps them. */
    unsigned char *record;
    unsigned char *old_record;
    /* Room for the fields of a new table, or the build of an empty index: freestanding, memory is an arena that takes
     * back only the block freed last, so nothing is allocated after the file's block while it is open (but the sort of
     * an index made anew). */
    unsigned char *work;
    int32_t reference;
    int32_t position;
    uint32_t position_record;
    unsigned char *position_key;
    int32_t gap;
    /* The last operation was a READ that read record read_record (REWRITE and DELETE of sequential access). */
    bool read_done;
    uint32_t read_record;
    /* Sequential WRITE: the last relative record number, the last RECORD KEY. */
    uint32_t relative_written;
    uint32_t relative_max;
    bool written;
    unsigned char *written_key;
};

static cob_rdd_file *open_files;

static bool is_numeric(const cob_rdd_item *item)
{
    return cob_rdd_item_kind(item) != COB_RDD_ALPHANUMERIC;
}

/* The width of a DISPLAY number's table field: its number's (Str()'s), and the first column. */
static uint32_t field_width(const cob_rdd_item *item)
{
    return cob_rdd_number_width(item) + 1;
}

/* The length of a key: a numeric key is Clipper's key of Str() in the width of a numeric field (xBase's key of the
 * field), an alphanumeric one the item's bytes. */
static uint32_t key_width(const cob_rdd_item *item)
{
    return is_numeric(item) ? field_width(item) : (uint32_t)item->length;
}

/* The width of an item's field in the table: a numeric field's for a DISPLAY number, else the item's bytes. */
static uint32_t table_field_length(const cob_rdd_item *item)
{
    return cob_rdd_item_kind(item) == COB_RDD_DISPLAY ? field_width(item) : (uint32_t)item->length;
}

/* Whether the records' lengths vary, and the width of the field of their length (the digits of the longest). */
static bool varying(const cob_rdd_desc *desc)
{
    return desc->record_min < desc->record_max;
}

static uint32_t length_width(const cob_rdd_desc *desc)
{
    char digits[COB_INTEGER_TEXT];
    return (uint32_t)cob_integer_text(desc->record_max, digits);
}

/* Pieces of one allocation: their offsets counted first (base NULL), then given out. */
typedef struct carve {
    unsigned char *base;
    size_t used;
} carve;

static void *take(carve *c, size_t size)
{
    size_t at = (c->used + ALIGN - 1) & ~(size_t)(ALIGN - 1);
    c->used = at + size;
    return c->base ? c->base + at : NULL;
}

static _Noreturn void description_error(const cob_rdd_desc *desc, const char *what)
{
    cob_runtime_error_name("the description of file '", desc->name, what);
}

/* The description is the compiler's: an error in it ends the program. */
static void check_description(const cob_rdd_desc *desc)
{
    if (desc->organization != COB_ORG_RELATIVE && desc->organization != COB_ORG_INDEXED)
        description_error(desc, "' is not of a relative or indexed file");
    if (desc->field_count < 1 || desc->record_max < 1 || desc->record_min < 0 || desc->record_min > desc->record_max)
        description_error(desc, "' has no record");
    int32_t offset = 0;
    for (int32_t i = 0; i < desc->field_count; i++) {
        const cob_rdd_item *item = &desc->fields[i];
        if (!cob_rdd_item_valid(item) ||
            (cob_rdd_item_kind(item) == COB_RDD_DISPLAY && !cob_rdd_dbf_field_fits('N', field_width(item), (uint32_t)cob_rdd_item_scale(item))))
            description_error(desc, "' has an item of a usage, size or scale a table cannot hold");
        if (item->offset != offset)
            description_error(desc, "' has fields that do not lie side by side in the record");
        offset += item->length;
    }
    if (offset != desc->record_max)
        description_error(desc, "' has fields that do not cover the record");
    uint64_t table_length = 1 + (varying(desc) ? length_width(desc) : 0);
    for (int32_t i = 0; i < desc->field_count; i++)
        table_length += table_field_length(&desc->fields[i]);
    if (!cob_rdd_dbf_size_fits((uint32_t)desc->field_count + (varying(desc) ? 1 : 0), table_length))
        description_error(desc, "' has more fields or a longer record than a table holds");
    if (desc->organization == COB_ORG_INDEXED && desc->key_count < 1)
        description_error(desc, "' has no RECORD KEY");
    for (int32_t k = 0; desc->organization == COB_ORG_INDEXED && k < desc->key_count; k++) {
        const cob_rdd_item *item = &desc->keys[k].item;
        uint32_t length = key_width(item);
        if (!cob_rdd_item_valid(item) || item->offset < 0 || item->offset + item->length > desc->record_max || length > COB_RDD_KEY_MAX)
            description_error(desc, "' has a key that is not in the record or longer than an index's keys");
    }
}

/* `text` after `out`, up to `end`: the end of what was written. */
static char *append_text(char *out, const char *end, const char *text)
{
    while (*text && out < end)
        *out++ = *text++;
    return out;
}

static char *append_number(char *out, uint32_t value)
{
    return out + cob_integer_text(value, out);
}

/* An index's file name: the table's whole name, then ".ntx" for the RECORD KEY and ".ntx<n>" for the n-th ALTERNATE
 * RECORD KEY.  Distinct tables get distinct names (an index name ends in "ntx" or in digits after it, which tells the
 * key, and the rest is the table's name). */
static void index_name(const cob_rdd_desc *desc, int32_t k, char *out)
{
    const char *room = out + cob_strlen(desc->name) + INDEX_SUFFIX - 1;
    char *end = append_text(out, room, desc->name);
    end = append_text(end, room, ".ntx");
    if (k > 0)
        end = append_number(end, (uint32_t)k);
    *end = '\0';
}

/* A table's field name from a COBOL data name: letters (upper case), digits and '_' for '-', at most 10, a letter
 * first ('F' put before another first character). */
static void field_name(const char *data_name, char *out)
{
    size_t n = 0;
    for (const char *p = data_name ? data_name : ""; *p && n < NAME_LENGTH; p++) {
        char c = *p >= 'a' && *p <= 'z' ? (char)(*p - 'a' + 'A') : *p == '-' ? '_' : *p;
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
            out[n++] = c;
    }
    if (n == 0 || out[0] < 'A' || out[0] > 'Z') {
        size_t kept = n < NAME_LENGTH ? n : NAME_LENGTH - 1;
        cob_copy(out + 1, out, kept);
        out[0] = 'F';
        n = kept + 1;
    }
    out[n] = '\0';
}

static bool name_taken(const field_map *fields, int32_t count, const char *name)
{
    int32_t length = (int32_t)cob_strlen(name);
    for (int32_t i = 0; i < count; i++)
        if ((int32_t)cob_strlen(fields[i].name) == length && cob_memcmp(fields[i].name, name, (size_t)length) == 0)
            return true;
    return false;
}

/* The fields' names, made unique by a number at the end in place of their last characters. */
static void name_fields(cob_rdd_file *f)
{
    for (int32_t i = 0; i < f->table_fields; i++) {
        char *name = f->fields[i].name;
        field_name(i < f->desc->field_count ? f->desc->fields[i].name : LENGTH_NAME, name);
        char base[COB_DBF_FIELD_NAME];
        cob_copy(base, name, sizeof base);
        for (uint32_t suffix = 2; name_taken(f->fields, i, name); suffix++) {
            char digits[COB_DBF_FIELD_NAME];
            size_t length = (size_t)(append_number(digits, suffix) - digits);
            size_t kept = cob_strlen(base) < NAME_LENGTH - length ? cob_strlen(base) : NAME_LENGTH - length;
            cob_copy(name, base, kept);
            cob_copy(name + kept, digits, length);
            name[kept + length] = '\0';
        }
    }
}

static cob_rdd_file *layout(const cob_rdd_desc *desc, carve *c)
{
    cob_rdd_file *f = take(c, sizeof *f);
    int32_t table_fields = desc->field_count + (varying(desc) ? 1 : 0);
    field_map *fields = take(c, (size_t)table_fields * sizeof *fields);
    int32_t keys = desc->organization == COB_ORG_INDEXED ? desc->key_count : 0;
    key_map *maps = take(c, (size_t)keys * sizeof *maps);
    uint32_t table_length = 1;
    for (int32_t i = 0; i < desc->field_count; i++) {
        const cob_rdd_item *item = &desc->fields[i];
        bool numeric = cob_rdd_item_kind(item) == COB_RDD_DISPLAY;
        uint32_t length = table_field_length(item);
        if (fields) {
            fields[i].table_offset = table_length;
            fields[i].table_length = length;
            fields[i].numeric = numeric;
            fields[i].first_column = numeric;
        }
        table_length += length;
    }
    if (varying(desc)) {
        if (fields) {
            fields[desc->field_count].table_offset = table_length;
            fields[desc->field_count].table_length = length_width(desc);
            fields[desc->field_count].numeric = true;
        }
        table_length += length_width(desc);
    }
    for (int32_t k = 0; k < keys; k++) {
        const cob_rdd_key *key = &desc->keys[k];
        uint32_t length = key_width(&key->item);
        cob_rdd_ntx *ntx = take(c, sizeof *ntx);
        unsigned char *new_key = take(c, length);
        unsigned char *old_key = take(c, length);
        char *name = take(c, cob_strlen(desc->name) + INDEX_SUFFIX);
        if (maps) {
            maps[k].length = length;
            maps[k].numeric = is_numeric(&key->item);
            maps[k].decimals = (uint32_t)cob_rdd_item_scale(&key->item);
            maps[k].unique = k == 0 || !key->duplicates;
            maps[k].new_key = new_key;
            maps[k].old_key = old_key;
            maps[k].index_name = name;
            maps[k].ntx = ntx;
            ntx->fd = -1;
            index_name(desc, k, name);
        }
    }
    unsigned char *table_record = take(c, table_length);
    unsigned char *undo_record = take(c, table_length);
    unsigned char *record = take(c, (size_t)desc->record_max);
    unsigned char *old_record = take(c, (size_t)desc->record_max);
    unsigned char *position_key = take(c, COB_RDD_KEY_MAX);
    unsigned char *written_key = take(c, COB_RDD_KEY_MAX);
    size_t work_size = (size_t)table_fields * sizeof(cob_rdd_dbf_field);
    for (int32_t k = 0; k < keys; k++) {
        const cob_rdd_item *item = &desc->keys[k].item;
        size_t build = cob_rdd_ntx_build_memory(key_width(item), 0);
        work_size = build > work_size ? build : work_size;
    }
    unsigned char *work = take(c, work_size);
    if (f) {
        f->desc = desc;
        f->indexed = desc->organization == COB_ORG_INDEXED;
        f->sequential = desc->access == COB_ACCESS_SEQUENTIAL;
        f->table_fields = table_fields;
        f->table_length = table_length;
        f->fields = fields;
        f->keys = maps;
        f->table_record = table_record;
        f->undo_record = undo_record;
        f->record = record;
        f->old_record = old_record;
        f->position_key = position_key;
        f->written_key = written_key;
        f->work = work;
        f->dbf.fd = -1;
    }
    return f;
}

/* The table record of a record; false when an item's bytes are no number that reads back as them and its field has
 * no first column to hold them. */
static bool to_table(const cob_rdd_file *f, const unsigned char *record, unsigned char *table)
{
    bool held = true;
    table[0] = COB_RDD_LIVE;
    for (int32_t i = 0; i < f->desc->field_count; i++) {
        const cob_rdd_item *item = &f->desc->fields[i];
        const field_map *field = &f->fields[i];
        unsigned char *out = table + field->table_offset;
        if (!field->numeric) {
            cob_rdd_item_bytes(item, record + item->offset, out, field->table_length);
            continue;
        }
        const unsigned char *data = record + item->offset;
        cob_rdd_number number;
        unsigned char again[COB_RDD_DIGITS_MAX + 2];
        if (!cob_rdd_item_get(item, data, &number)) {
            cob_fill(out, ' ', field->table_length);
            continue;
        }
        cob_rdd_item_put(item, again, &number);
        if (cob_memcmp(again, data, (size_t)item->length) == 0) {
            cob_rdd_number_text(&number, field->table_length, (uint32_t)cob_rdd_item_scale(item), (char *)out);
            continue;
        }
        if (!field->first_column) {
            cob_fill(out, ' ', field->table_length);
            held = false;
            continue;
        }
        out[0] = RAW_MARK;
        cob_copy(out + 1, data, (size_t)item->length);
        cob_fill(out + 1 + item->length, ' ', field->table_length - 1 - (uint32_t)item->length);
    }
    if (f->table_fields > f->desc->field_count) {
        const field_map *field = &f->fields[f->desc->field_count];
        cob_rdd_number number = { false, 0, 0, { 0 } };
        number.count = (uint32_t)cob_integer_text(f->written_length, number.digits);
        cob_rdd_number_text(&number, field->table_length, 0, (char *)table + field->table_offset);
    }
    return held;
}

/* The record of a table record; returns its length (record_max unless the table keeps each record's). */
static int32_t from_table(const cob_rdd_file *f, const unsigned char *table, unsigned char *record)
{
    for (int32_t i = 0; i < f->desc->field_count; i++) {
        const cob_rdd_item *item = &f->desc->fields[i];
        const field_map *field = &f->fields[i];
        const unsigned char *text = table + field->table_offset;
        if (!field->numeric) {
            cob_rdd_item_bytes(item, text, record + item->offset, field->table_length);
            continue;
        }
        if (field->first_column && text[0] == RAW_MARK) {
            cob_copy(record + item->offset, text + 1, (size_t)item->length);
            continue;
        }
        cob_rdd_number number;
        if (cob_rdd_number_parse((const char *)text, field->table_length, (uint32_t)cob_rdd_item_scale(item), &number))
            cob_rdd_item_put(item, record + item->offset, &number);
        else
            cob_fill(record + item->offset, ' ', (size_t)item->length);
    }
    int32_t length = f->desc->record_max;
    if (f->table_fields > f->desc->field_count) {
        const field_map *field = &f->fields[f->desc->field_count];
        cob_rdd_number number;
        if (cob_rdd_number_parse((const char *)table + field->table_offset, field->table_length, 0, &number)) {
            int64_t value = 0;
            for (uint32_t i = 0; i < number.count; i++)
                value = value * 10 + (number.digits[i] - '0');
            if (value >= f->desc->record_min && value <= f->desc->record_max)
                length = (int32_t)value;
        }
    }
    return length;
}

static void make_key(const cob_rdd_file *f, int32_t k, const unsigned char *record, unsigned char *out)
{
    const cob_rdd_item *item = &f->desc->keys[k].item;
    const key_map *key = &f->keys[k];
    if (!key->numeric) {
        /* A group key's bytes are the table's: a COMP-5 item in it little-endian (cob_rdd_item_bytes), so the index
         * orders the same on every host. */
        cob_copy(out, record + item->offset, key->length);
        for (int32_t i = 0; i < f->desc->field_count; i++) {
            const cob_rdd_item *field = &f->desc->fields[i];
            if (field->offset >= item->offset && field->offset + field->length <= item->offset + (int32_t)key->length)
                cob_rdd_item_bytes(field, record + field->offset, out + (field->offset - item->offset), (uint32_t)field->length);
        }
        return;
    }
    cob_rdd_number number;
    cob_rdd_item_get(item, record + item->offset, &number);
    cob_rdd_number_text(&number, key->length, key->decimals, (char *)out);
    cob_rdd_numeric_key(out, key->length);
}

static void make_keys(const cob_rdd_file *f, const unsigned char *record, bool old)
{
    for (int32_t k = 0; k < f->desc->key_count; k++)
        make_key(f, k, record, old ? f->keys[k].old_key : f->keys[k].new_key);
}

/* The record area's first `length` bytes, then spaces, as the table holds it: its numbers in the table's form.  False
 * when the table cannot hold it (to_table). */
static bool prepare(cob_rdd_file *f, const unsigned char *record, int32_t length)
{
    cob_copy(f->record, record, (size_t)length);
    cob_fill(f->record + length, ' ', (size_t)(f->desc->record_max - length));
    f->written_length = length;
    bool held = to_table(f, f->record, f->table_record);
    from_table(f, f->table_record, f->record);
    return held;
}

/* Record `number` of the table into table_record: 1 when it is a record, 0 when deleted or past the end, -1 after an
 * error. */
static int load_record(cob_rdd_file *f, uint32_t number)
{
    if (number < 1 || number > f->dbf.records)
        return 0;
    if (!cob_rdd_dbf_read(&f->dbf, number, f->table_record))
        return -1;
    return f->table_record[0] != COB_RDD_DELETED;
}

/* The first record from `from` on (NEXT) or back (PREVIOUS). */
static int relative_scan(cob_rdd_file *f, int64_t from, int32_t direction, uint32_t *number)
{
    if (direction == COB_RDD_NEXT) {
        for (int64_t n = from < 1 ? 1 : from; n <= f->dbf.records; n++) {
            int r = load_record(f, (uint32_t)n);
            if (r != 0) {
                *number = (uint32_t)n;
                return r;
            }
        }
        return 0;
    }
    for (int64_t n = from > f->dbf.records ? f->dbf.records : from; n >= 1; n--) {
        int r = load_record(f, (uint32_t)n);
        if (r != 0) {
            *number = (uint32_t)n;
            return r;
        }
    }
    return 0;
}

static int step(cob_rdd_ntx *x, int32_t direction, uint32_t *number)
{
    return direction == COB_RDD_NEXT ? cob_rdd_ntx_next(x, number) : cob_rdd_ntx_prev(x, number);
}

/* From the cursor's entry (r: the result that placed it), the first entry of a record in `direction`: an index another
 * program kept may name deleted records. */
static int settle(cob_rdd_file *f, cob_rdd_ntx *x, int r, uint32_t *number, int32_t direction)
{
    while (r > 0) {
        int live = load_record(f, *number);
        if (live != 0)
            return live;
        r = step(x, direction, number);
    }
    return r;
}

static int seek(cob_rdd_ntx *x, const unsigned char *key, uint32_t length, int32_t relation, uint32_t *number)
{
    switch (relation) {
    case COB_RDD_FIRST:
        return cob_rdd_ntx_first(x, number);
    case COB_RDD_LAST:
        return cob_rdd_ntx_last(x, number);
    case COB_RDD_GREATER:
        return cob_rdd_ntx_seek(x, key, length, true, false, number);
    case COB_RDD_LESS:
        return cob_rdd_ntx_seek(x, key, length, false, true, number);
    case COB_RDD_NOT_GREATER:
        return cob_rdd_ntx_seek(x, key, length, true, true, number);
    default:
        return cob_rdd_ntx_seek(x, key, length, false, false, number);
    }
}

static int32_t relation_direction(int32_t relation)
{
    return relation == COB_RDD_LESS || relation == COB_RDD_NOT_GREATER || relation == COB_RDD_LAST ? COB_RDD_PREVIOUS
                                                                                                    : COB_RDD_NEXT;
}

/* The record of the first entry relating so to `key` (its first `length` bytes); for EQUAL, one of that key. */
static int find_key(cob_rdd_file *f, int32_t k, const unsigned char *key, uint32_t length, int32_t relation, uint32_t *number)
{
    cob_rdd_ntx *x = f->keys[k].ntx;
    int r = settle(f, x, seek(x, key, length, relation, number), number, relation_direction(relation));
    if (r <= 0 || relation != COB_RDD_EQUAL)
        return r;
    unsigned char found[COB_RDD_KEY_MAX];
    if (!cob_rdd_ntx_key(x, found))
        return -1;
    return cob_rdd_compare(found, key, length) == 0;
}

/* The entry of the position, the cursor on it: 1 when there, 0 when it went (the cursor then nowhere). */
static int place_cursor(cob_rdd_file *f, cob_rdd_ntx *x)
{
    if (cob_rdd_ntx_at(x, f->position_record))
        return 1;
    return cob_rdd_ntx_find(x, f->position_key, f->position_record);
}

/* The record a sequential READ reads in the order of the key of reference. */
static int index_target(cob_rdd_file *f, int32_t direction, uint32_t *number)
{
    cob_rdd_ntx *x = f->keys[f->reference].ntx;
    uint32_t length = f->keys[f->reference].length;
    bool backward = direction == COB_RDD_PREVIOUS;
    int32_t kind = f->position;
    if (kind == POSITION_FIRST)
        return backward ? 0 : settle(f, x, cob_rdd_ntx_first(x, number), number, direction);
    if (kind == POSITION_GAP && f->gap == GAP_KEY)
        return settle(f, x, cob_rdd_ntx_seek(x, f->position_key, length, false, backward, number), number, direction);
    int r = place_cursor(f, x);
    *number = f->position_record;
    if (r == 0) {
        /* The entry is not there: the records after (before) its key. */
        r = cob_rdd_ntx_seek(x, f->position_key, length, kind != POSITION_AT || backward, backward, number);
        return settle(f, x, r, number, direction);
    }
    bool steps = kind == POSITION_ON || (kind == POSITION_GAP && (f->gap == GAP_BEFORE) == backward);
    if (r > 0 && steps)
        r = step(x, direction, number);
    return settle(f, x, r, number, direction);
}

static int relative_target(cob_rdd_file *f, int32_t direction, uint32_t *number)
{
    int64_t at = f->position_record;
    switch (f->position) {
    case POSITION_FIRST:
        return direction == COB_RDD_NEXT ? relative_scan(f, 1, direction, number) : 0;
    case POSITION_ON:
        return relative_scan(f, direction == COB_RDD_NEXT ? at + 1 : at - 1, direction, number);
    default:
        return relative_scan(f, at, direction, number);
    }
}

/* Status 02 of a READ: the record after the one read (before it, reading backward) has its key.  The cursor moves:
 * the next READ finds its entry again. */
static int duplicate_follows(cob_rdd_file *f, int32_t direction)
{
    if (f->keys[f->reference].unique)
        return 0;
    cob_rdd_ntx *x = f->keys[f->reference].ntx;
    uint32_t other;
    int r = settle(f, x, step(x, direction, &other), &other, direction);
    if (r <= 0)
        return r;
    unsigned char key[COB_RDD_KEY_MAX];
    if (!cob_rdd_ntx_key(x, key))
        return -1;
    return cob_rdd_compare(key, f->position_key, f->keys[f->reference].length) == 0;
}

/* The record just found (in table_record, the cursor of the key of reference on its entry) becomes the record read. */
static int32_t deliver(cob_rdd_file *f, unsigned char *record, uint32_t number, int32_t direction)
{
    int32_t status = COB_STATUS_OK;
    f->read_length = from_table(f, f->table_record, record);
    f->position = POSITION_ON;
    f->position_record = number;
    f->read_done = true;
    f->read_record = number;
    if (f->indexed) {
        if (!cob_rdd_ntx_key(f->keys[f->reference].ntx, f->position_key))
            return COB_STATUS_PERMANENT;
        int r = duplicate_follows(f, direction);
        if (r < 0)
            return COB_STATUS_PERMANENT;
        if (r)
            status = COB_STATUS_DUPLICATE;
    }
    return status;
}

static int32_t not_found(cob_rdd_file *f, int r, int32_t status)
{
    f->position = POSITION_NONE;
    return r < 0 ? COB_STATUS_PERMANENT : status;
}

static bool reads(const cob_rdd_file *f)
{
    return cob_mode_reads(f->mode);
}

static void check_key(const cob_rdd_file *f, int32_t key)
{
    if (key < 0 || key >= f->desc->key_count)
        description_error(f->desc, "' has no such key");
}

int32_t cob_rdd_read(cob_rdd_file *f, unsigned char *record, int32_t direction, int64_t *relative)
{
    if (!f || !reads(f))
        return COB_STATUS_NOT_INPUT;
    f->read_done = false;
    if (f->position == POSITION_NONE)
        return COB_STATUS_NO_NEXT;
    if (f->absent)
        return not_found(f, 0, COB_STATUS_AT_END);
    uint32_t number = 0;
    int r = f->indexed ? index_target(f, direction, &number) : relative_target(f, direction, &number);
    if (r <= 0)
        return not_found(f, r, COB_STATUS_AT_END);
    if (!f->indexed && number > f->relative_max)
        return not_found(f, 0, COB_STATUS_RELATIVE_TOO_LARGE);
    if (relative && !f->indexed)
        *relative = number;
    return deliver(f, record, number, direction);
}

int32_t cob_rdd_read_key(cob_rdd_file *f, unsigned char *record, int32_t key, int64_t relative)
{
    if (!f || !reads(f))
        return COB_STATUS_NOT_INPUT;
    f->read_done = false;
    if (f->absent)
        return not_found(f, 0, COB_STATUS_NOT_FOUND);
    uint32_t number = 0;
    int r;
    if (f->indexed) {
        check_key(f, key);
        prepare(f, record, f->desc->record_max);
        make_key(f, key, f->record, f->keys[key].new_key);
        r = find_key(f, key, f->keys[key].new_key, f->keys[key].length, COB_RDD_EQUAL, &number);
        if (r > 0)
            f->reference = key;
    } else {
        number = relative >= 1 && relative <= f->dbf.records ? (uint32_t)relative : 0;
        r = load_record(f, number);
    }
    if (r <= 0)
        return not_found(f, r, COB_STATUS_NOT_FOUND);
    return deliver(f, record, number, COB_RDD_NEXT);
}

int32_t cob_rdd_start(cob_rdd_file *f, const unsigned char *record, int32_t key, int32_t relation, int32_t length,
                      int64_t relative)
{
    if (!f || !reads(f))
        return COB_STATUS_NOT_INPUT;
    f->read_done = false;
    if (f->absent)
        return not_found(f, 0, COB_STATUS_NOT_FOUND);
    uint32_t number = 0;
    int r;
    if (f->indexed) {
        check_key(f, key);
        key_map *map = &f->keys[key];
        prepare(f, record, f->desc->record_max);
        make_key(f, key, f->record, map->new_key);
        uint32_t compared = map->numeric || length <= 0 || (uint32_t)length > map->length ? map->length : (uint32_t)length;
        r = find_key(f, key, map->new_key, compared, relation, &number);
        if (r > 0) {
            f->reference = key;
            if (!cob_rdd_ntx_key(map->ntx, f->position_key))
                r = -1;
        }
    } else if (relation == COB_RDD_EQUAL) {
        number = relative >= 1 && relative <= f->dbf.records ? (uint32_t)relative : 0;
        r = load_record(f, number);
    } else {
        int64_t from = relation == COB_RDD_FIRST ? 1
                       : relation == COB_RDD_LAST ? (int64_t)f->dbf.records
                       : relation == COB_RDD_GREATER ? relative + 1
                       : relation == COB_RDD_LESS ? relative - 1
                       : relative;
        r = relative_scan(f, from, relation_direction(relation), &number);
    }
    if (r <= 0)
        return not_found(f, r, COB_STATUS_NOT_FOUND);
    f->position = POSITION_AT;
    f->position_record = number;
    return COB_STATUS_OK;
}

/* The record of the entry next to (key, number) in `direction` when it has that key: 1, 0 when none, -1 after an
 * error. */
static int neighbour_of_key(cob_rdd_file *f, cob_rdd_ntx *x, const unsigned char *key, uint32_t number, int32_t direction,
                            uint32_t *neighbour)
{
    int r = cob_rdd_ntx_find(x, key, number);
    if (r > 0)
        r = settle(f, x, step(x, direction, neighbour), neighbour, direction);
    unsigned char found[COB_RDD_KEY_MAX];
    if (r <= 0)
        return r;
    if (!cob_rdd_ntx_key(x, found))
        return -1;
    return cob_rdd_compare(found, key, x->key_length) == 0;
}

/* Index k loses the entry (key, number).  A position on it, or a gap anchored to it, becomes the gap where it was:
 * before the next record of its key, else after the record of its key before it (a record of the key written later
 * goes after that one), else before the key. */
static bool remove_entry(cob_rdd_file *f, int32_t k, const unsigned char *key, uint32_t number)
{
    cob_rdd_ntx *x = f->keys[k].ntx;
    uint32_t length = f->keys[k].length;
    bool on = f->position == POSITION_ON || f->position == POSITION_AT || (f->position == POSITION_GAP && f->gap != GAP_KEY);
    if (k == f->reference && on && f->position_record == number && cob_rdd_compare(f->position_key, key, length) == 0) {
        uint32_t neighbour = 0;
        int r = neighbour_of_key(f, x, key, number, COB_RDD_NEXT, &neighbour);
        f->gap = GAP_BEFORE;
        if (r == 0) {
            r = neighbour_of_key(f, x, key, number, COB_RDD_PREVIOUS, &neighbour);
            f->gap = r > 0 ? GAP_AFTER : GAP_KEY;
        }
        if (r < 0)
            return false;
        f->position = POSITION_GAP;
        f->position_record = neighbour;
    }
    return cob_rdd_ntx_delete(x, key, number);
}

/* The record other than `except` that has key `key` in index k: 1 (its number in *number), 0 when none.  Entries of
 * deleted records (an index another program kept) are removed on the way. */
static int key_owner(cob_rdd_file *f, int32_t k, const unsigned char *key, uint32_t except, uint32_t *number)
{
    cob_rdd_ntx *x = f->keys[k].ntx;
    uint32_t length = f->keys[k].length;
    int r = cob_rdd_ntx_seek(x, key, length, false, false, number);
    while (r > 0) {
        unsigned char found[COB_RDD_KEY_MAX];
        if (!cob_rdd_ntx_key(x, found))
            return -1;
        if (cob_rdd_compare(found, key, length) != 0)
            return 0;
        int live = load_record(f, *number);
        if (live < 0)
            return -1;
        if (live && *number != except)
            return 1;
        if (!live) {
            if (!remove_entry(f, k, key, *number))
                return -1;
            r = cob_rdd_ntx_seek(x, key, length, false, false, number);
        } else {
            r = cob_rdd_ntx_next(x, number);
        }
    }
    return r;
}

/* The changes of an indexed WRITE, REWRITE or DELETE (TABLE_*): what undo_table puts back. */
enum { TABLE_UNCHANGED, TABLE_APPENDED, TABLE_REWRITTEN, TABLE_DELETED };

static bool flush_indexes(cob_rdd_file *f)
{
    bool ok = true;
    for (int32_t k = 0; f->indexed && k < f->desc->key_count; k++)
        if (!cob_rdd_ntx_flush(f->keys[k].ntx))
            ok = false;
    return ok;
}

/* The end of an operation's checks: the entries of deleted records key_owner removed on the way are written, whatever
 * the checks found (`status`). */
static int32_t checked(cob_rdd_file *f, int32_t status)
{
    return flush_indexes(f) ? status : COB_STATUS_PERMANENT;
}

/* Starts the changes of an operation, which finish keeps, or undoes with the table's change (`change` of record
 * `number`). */
static void begin(cob_rdd_file *f, int32_t change, uint32_t number)
{
    f->change = change;
    f->change_number = number;
    for (int32_t k = 0; f->indexed && k < f->desc->key_count; k++)
        cob_rdd_ntx_begin(f->keys[k].ntx);
}

static void undo_table(cob_rdd_file *f)
{
    if (f->change == TABLE_APPENDED)
        cob_rdd_dbf_truncate(&f->dbf, f->change_number - 1);
    else if (f->change == TABLE_REWRITTEN)
        cob_rdd_dbf_write(&f->dbf, f->change_number, f->undo_record);
    else if (f->change == TABLE_DELETED)
        cob_rdd_dbf_set_deleted(&f->dbf, f->change_number, false);
    f->change = TABLE_UNCHANGED;
}

/* Ends the changes begun: written (the status stays), or, when `ok` is false or they cannot be written, undone in the
 * indexes and the table, so that the file is as before the operation (status 30). */
static int32_t finish(cob_rdd_file *f, int32_t status, bool ok)
{
    ok = ok && flush_indexes(f);
    for (int32_t k = 0; f->indexed && k < f->desc->key_count; k++) {
        if (ok)
            cob_rdd_ntx_end(f->keys[k].ntx);
        else
            cob_rdd_ntx_rollback(f->keys[k].ntx);
    }
    if (ok) {
        f->change = TABLE_UNCHANGED;
        return status;
    }
    undo_table(f);
    return COB_STATUS_PERMANENT;
}

static bool writes(const cob_rdd_file *f)
{
    return f->mode == COB_OPEN_OUTPUT || f->mode == COB_OPEN_EXTEND || (f->mode == COB_OPEN_IO && !f->sequential);
}

static int32_t write_relative(cob_rdd_file *f, int64_t *relative)
{
    int64_t number = f->sequential ? (int64_t)f->relative_written + 1 : relative ? *relative : 0;
    if (number < 1 || number > f->relative_max)
        return COB_STATUS_BOUNDARY;
    int r = load_record(f, (uint32_t)number);
    if (r != 0)
        return r < 0 ? COB_STATUS_PERMANENT : COB_STATUS_DUPLICATE_KEY;
    bool ok = true;
    if (number <= f->dbf.records) {
        to_table(f, f->record, f->table_record);
        ok = cob_rdd_dbf_write(&f->dbf, (uint32_t)number, f->table_record);
    } else {
        cob_fill(f->table_record, ' ', f->table_length);
        f->table_record[0] = COB_RDD_DELETED;
        if (f->dbf.records + 1 < number)
            ok = cob_rdd_dbf_append_copies(&f->dbf, f->table_record, (uint32_t)(number - 1 - f->dbf.records));
        to_table(f, f->record, f->table_record);
        ok = ok && cob_rdd_dbf_append(&f->dbf, f->table_record);
    }
    if (!ok)
        return COB_STATUS_PERMANENT;
    if (f->sequential) {
        f->relative_written = (uint32_t)number;
        if (relative)
            *relative = number;
    }
    return COB_STATUS_OK;
}

static int32_t write_indexed(cob_rdd_file *f)
{
    const key_map *primary = &f->keys[0];
    make_keys(f, f->record, false);
    if (f->sequential && f->written && cob_rdd_compare(primary->new_key, f->written_key, primary->length) <= 0)
        return COB_STATUS_SEQUENCE;
    int32_t status = COB_STATUS_OK;
    for (int32_t k = 0; k < f->desc->key_count; k++) {
        uint32_t other;
        int r = key_owner(f, k, f->keys[k].new_key, 0, &other);
        if (r < 0)
            return checked(f, COB_STATUS_PERMANENT);
        if (r > 0 && f->keys[k].unique)
            return checked(f, COB_STATUS_DUPLICATE_KEY);
        if (r > 0)
            status = COB_STATUS_DUPLICATE;
    }
    if (checked(f, COB_STATUS_OK) != COB_STATUS_OK)
        return COB_STATUS_PERMANENT;
    uint32_t number = f->dbf.records + 1;
    begin(f, TABLE_APPENDED, number);
    to_table(f, f->record, f->table_record);
    bool ok = cob_rdd_dbf_append(&f->dbf, f->table_record);
    for (int32_t k = 0; k < f->desc->key_count; k++)
        ok = ok && cob_rdd_ntx_insert(f->keys[k].ntx, f->keys[k].new_key, number);
    status = finish(f, status, ok);
    if (status == COB_STATUS_PERMANENT)
        return status;
    if (f->sequential) {
        f->written = true;
        cob_copy(f->written_key, primary->new_key, primary->length);
    }
    return status;
}

int32_t cob_rdd_write(cob_rdd_file *f, const unsigned char *record, int32_t length, int64_t *relative)
{
    if (!f || !writes(f))
        return COB_STATUS_NOT_OUTPUT;
    f->read_done = false;
    if (length < f->desc->record_min || length > f->desc->record_max)
        return COB_STATUS_RECORD_SIZE;
    if (!prepare(f, record, length))
        return COB_STATUS_NOT_HELD;
    return f->indexed ? write_indexed(f) : write_relative(f, relative);
}

/* The record REWRITE and DELETE replace: the record last read (sequential access), else the record of the key (the
 * relative record number) of the record area.  Its number in *number, its keys as old keys. */
static int32_t replaced_record(cob_rdd_file *f, bool had_read, int64_t relative, uint32_t *number)
{
    int r;
    if (f->sequential) {
        if (!had_read)
            return COB_STATUS_NO_READ;
        *number = f->read_record;
        r = load_record(f, *number);
    } else if (f->indexed) {
        make_key(f, 0, f->record, f->keys[0].new_key);
        r = key_owner(f, 0, f->keys[0].new_key, 0, number);
        r = r > 0 ? load_record(f, *number) : r;
    } else {
        *number = relative >= 1 && relative <= f->dbf.records ? (uint32_t)relative : 0;
        r = load_record(f, *number);
    }
    if (r <= 0)
        return r < 0 ? COB_STATUS_PERMANENT : f->sequential ? COB_STATUS_NO_READ : COB_STATUS_NOT_FOUND;
    if (f->indexed) {
        from_table(f, f->table_record, f->old_record);
        make_keys(f, f->old_record, true);
    }
    return COB_STATUS_OK;
}

int32_t cob_rdd_rewrite(cob_rdd_file *f, const unsigned char *record, int32_t length, int64_t relative)
{
    if (!f || f->mode != COB_OPEN_IO)
        return COB_STATUS_NOT_I_O;
    bool had_read = f->read_done;
    f->read_done = false;
    if (length < f->desc->record_min || length > f->desc->record_max)
        return COB_STATUS_RECORD_SIZE;
    if (!prepare(f, record, length))
        return COB_STATUS_NOT_HELD;
    uint32_t number = 0;
    int32_t status = replaced_record(f, had_read, relative, &number);
    if (status != COB_STATUS_OK)
        return checked(f, status);
    cob_copy(f->undo_record, f->table_record, f->table_length);
    if (f->indexed) {
        make_keys(f, f->record, false);
        if (cob_rdd_compare(f->keys[0].new_key, f->keys[0].old_key, f->keys[0].length) != 0)
            return checked(f, f->sequential ? COB_STATUS_SEQUENCE : COB_STATUS_NOT_FOUND);
        for (int32_t k = 1; k < f->desc->key_count; k++) {
            key_map *key = &f->keys[k];
            if (cob_rdd_compare(key->new_key, key->old_key, key->length) == 0)
                continue;
            uint32_t other;
            int r = key_owner(f, k, key->new_key, number, &other);
            if (r < 0)
                return checked(f, COB_STATUS_PERMANENT);
            if (r > 0 && key->unique)
                return checked(f, COB_STATUS_DUPLICATE_KEY);
            if (r > 0)
                status = COB_STATUS_DUPLICATE;
        }
    }
    if (checked(f, COB_STATUS_OK) != COB_STATUS_OK)
        return COB_STATUS_PERMANENT;
    begin(f, TABLE_REWRITTEN, number);
    to_table(f, f->record, f->table_record);
    bool ok = cob_rdd_dbf_write(&f->dbf, number, f->table_record);
    for (int32_t k = 1; ok && f->indexed && k < f->desc->key_count; k++) {
        key_map *key = &f->keys[k];
        if (cob_rdd_compare(key->new_key, key->old_key, key->length) != 0)
            ok = remove_entry(f, k, key->old_key, number) && cob_rdd_ntx_insert(key->ntx, key->new_key, number);
    }
    return finish(f, status, ok);
}

int32_t cob_rdd_delete(cob_rdd_file *f, const unsigned char *record, int64_t relative)
{
    if (!f || f->mode != COB_OPEN_IO)
        return COB_STATUS_NOT_I_O;
    bool had_read = f->read_done;
    f->read_done = false;
    if (f->indexed && !f->sequential)
        prepare(f, record, f->desc->record_max);
    uint32_t number = 0;
    int32_t status = checked(f, replaced_record(f, had_read, relative, &number));
    if (status != COB_STATUS_OK)
        return status;
    begin(f, TABLE_DELETED, number);
    bool ok = true;
    for (int32_t k = 0; f->indexed && k < f->desc->key_count; k++)
        ok = ok && remove_entry(f, k, f->keys[k].old_key, number);
    ok = ok && cob_rdd_dbf_set_deleted(&f->dbf, number, true);
    return finish(f, COB_STATUS_OK, ok);
}

/* The table's field, from field *t on, that holds table byte `offset` (asked in order: *t only goes up). */
static bool table_field_at(cob_rdd_file *f, uint32_t *t, uint32_t offset, cob_rdd_dbf_field *field)
{
    for (; *t < f->dbf.field_count; (*t)++) {
        if (!cob_rdd_dbf_read_field(&f->dbf, *t, field))
            return false;
        if (offset < field->offset + field->length)
            return offset >= field->offset;
    }
    return false;
}

/* The table's fields over table bytes [start, start + length) (bytes held as they are), however the table splits them:
 * each whole field by its name, a part of one by SUBSTR.  NULL when the table's fields cannot be read. */
static char *append_bytes(cob_rdd_file *f, uint32_t *t, char *at, const char *out, const char *end, uint32_t start, uint32_t length)
{
    cob_rdd_dbf_field field;
    while (length > 0) {
        if (!table_field_at(f, t, start, &field))
            return NULL;
        uint32_t part = field.offset + field.length - start;
        part = part < length ? part : length;
        if (at != out)
            at = append_text(at, end, "+");
        if (start == field.offset && part == field.length)
            at = append_text(at, end, field.name);
        else {
            char number[COB_INTEGER_TEXT + 1];
            at = append_text(at, end, "SUBSTR(");
            at = append_text(at, end, field.name);
            at = append_text(at, end, ",");
            *append_number(number, start - field.offset + 1) = '\0';
            at = append_text(at, end, number);
            at = append_text(at, end, ",");
            *append_number(number, part) = '\0';
            at = append_text(at, end, number);
            at = append_text(at, end, ")");
        }
        start += part;
        length -= part;
    }
    return at;
}

/* The key expression an index of key k gets: the expression of the table's fields (by the names the table gives them,
 * so that xBase reads it) that an xBase program evaluates to the same bytes, where there is one (docs/FILES.md,
 * "Keys"); empty when the table's fields cannot be read. */
static void key_expression(cob_rdd_file *f, int32_t k, char *out)
{
    const cob_rdd_item *key = &f->desc->keys[k].item;
    char *at = out;
    char *end = out + COB_RDD_KEY_MAX;
    uint32_t t = 0;
    /* Bytes held as they are, in the table, not yet in the expression: one run however many items hold them. */
    uint32_t run_start = 0;
    uint32_t run_length = 0;
    for (int32_t i = 0; at && i < f->desc->field_count; i++) {
        const cob_rdd_item *item = &f->desc->fields[i];
        int32_t from = item->offset > key->offset ? item->offset : key->offset;
        int32_t to = item->offset + item->length < key->offset + key->length ? item->offset + item->length
                                                                             : key->offset + key->length;
        if (from >= to)
            continue;
        if (!f->fields[i].numeric) {
            uint32_t start = f->fields[i].table_offset + (uint32_t)(from - item->offset);
            if (run_length && start != run_start + run_length) {
                at = append_bytes(f, &t, at, out, end, run_start, run_length);
                run_length = 0;
            }
            if (!run_length)
                run_start = start;
            run_length += (uint32_t)(to - from);
            continue;
        }
        if (run_length) {
            at = append_bytes(f, &t, at, out, end, run_start, run_length);
            run_length = 0;
        }
        cob_rdd_dbf_field field;
        if (!at || !table_field_at(f, &t, f->fields[i].table_offset, &field)) {
            at = NULL;
            break;
        }
        if (at != out)
            at = append_text(at, end, "+");
        bool whole = from == item->offset && to == item->offset + item->length;
        if (f->keys[k].numeric || !whole || (item->attr->flags & COB_FLAG_SIGNED)) {
            at = append_text(at, end, field.name);
            continue;
        }
        char number[COB_INTEGER_TEXT + 1];
        at = append_text(at, end, "STRZERO(");
        at = append_text(at, end, field.name);
        if (cob_rdd_item_scale(item)) {
            at = append_text(at, end, "*1");
            for (int32_t z = 0; z < cob_rdd_item_scale(item); z++)
                at = append_text(at, end, "0");
        }
        at = append_text(at, end, ",");
        *append_number(number, (uint32_t)item->length) = '\0';
        at = append_text(at, end, number);
        at = append_text(at, end, ")");
    }
    if (at && run_length)
        at = append_bytes(f, &t, at, out, end, run_start, run_length);
    if (at)
        *at = '\0';
    else
        *out = '\0';
}

static void index_info(cob_rdd_file *f, int32_t k, char *expression, cob_rdd_ntx_info *info)
{
    key_expression(f, k, expression);
    info->expression = expression;
    info->key_length = f->keys[k].length;
    info->key_decimals = f->keys[k].decimals;
    info->unique = f->keys[k].unique;
    info->descending = false;
}

/* Keys of one length side by side, sorted through their indices. */
typedef struct key_table {
    const unsigned char *keys;
    uint32_t length;
} key_table;

static int compare_table_keys(const void *context, uint32_t a, uint32_t b)
{
    const key_table *t = context;
    return cob_rdd_compare(t->keys + (size_t)a * t->length, t->keys + (size_t)b * t->length, t->length);
}

/* Makes index k anew from the table's records (INDEX ON: the entries sorted, unique keys the first record's). */
static bool sort_memory_denied;

void cob_rdd_test_deny_sort_memory(bool deny)
{
    sort_memory_denied = deny;
}

static bool rebuild_index(cob_rdd_file *f, int32_t k)
{
    key_map *key = &f->keys[k];
    char expression[COB_RDD_KEY_MAX + 1];
    cob_rdd_ntx_info info;
    index_info(f, k, expression, &info);
    uint32_t count = 0;
    for (uint32_t n = 1; n <= f->dbf.records; n++) {
        int r = load_record(f, n);
        if (r < 0)
            return false;
        count += (uint32_t)r;
    }
    /* Each entry: its key, its record number and two order slots; a size past size_t (a 32-bit host) is no memory. */
    size_t per_entry = key->length + 3 * sizeof(uint32_t);
    size_t building = cob_rdd_ntx_build_memory(key->length, count);
    bool fits = count <= (SIZE_MAX - ALIGN - building) / per_entry;
    size_t sorting = fits ? ((size_t)count * per_entry + ALIGN - 1) & ~(size_t)(ALIGN - 1) : 0;
    unsigned char *memory = fits && !sort_memory_denied ? cob_os_alloc(sorting + building) : NULL;
    if (!memory) {
        /* No room to sort: an empty index, the entries added one by one. */
        bool ok = cob_rdd_ntx_build(key->index_name, &info, NULL, NULL, NULL, 0, f->work) &&
                  cob_rdd_ntx_open(key->ntx, key->index_name, true) == COB_RDD_OPENED;
        for (uint32_t n = 1; ok && n <= f->dbf.records; n++) {
            int r = load_record(f, n);
            ok = r >= 0;
            if (r <= 0)
                continue;
            from_table(f, f->table_record, f->old_record);
            make_key(f, k, f->old_record, key->old_key);
            ok = cob_rdd_ntx_insert(key->ntx, key->old_key, n);
        }
        return cob_rdd_ntx_close(key->ntx) && ok;
    }
    uint32_t *records = (uint32_t *)(void *)memory;
    uint32_t *order = records + count;
    uint32_t *work = order + count;
    unsigned char *keys = (unsigned char *)(work + count);
    uint32_t entries = 0;
    bool ok = true;
    for (uint32_t n = 1; ok && n <= f->dbf.records; n++) {
        int r = load_record(f, n);
        ok = r >= 0;
        if (r <= 0)
            continue;
        from_table(f, f->table_record, f->old_record);
        make_key(f, k, f->old_record, keys + (size_t)entries * key->length);
        records[entries] = n;
        order[entries] = entries;
        entries++;
    }
    key_table table = { keys, key->length };
    cob_merge_sort(order, work, entries, compare_table_keys, &table);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < entries; i++)
        if (!key->unique || kept == 0 ||
            cob_rdd_compare(keys + (size_t)order[i] * key->length, keys + (size_t)order[kept - 1] * key->length, key->length) != 0)
            order[kept++] = order[i];
    ok = ok && cob_rdd_ntx_build(key->index_name, &info, keys, records, order, kept, memory + sorting);
    cob_os_free(memory);
    return ok;
}

static void close_files(cob_rdd_file *f, bool *ok)
{
    for (int32_t k = 0; f->indexed && k < f->desc->key_count; k++)
        if (!cob_rdd_ntx_close(f->keys[k].ntx))
            *ok = false;
    if (!cob_rdd_dbf_close(&f->dbf))
        *ok = false;
}

/* Whether a file can be written: one that exists opened for writing, one that does not made (then removed again), so
 * that OPEN OUTPUT empties nothing when a file it makes cannot be. */
static bool writable_file(const char *name)
{
    bool exists = cob_os_exists(name);
    int fd = cob_os_open(name, exists ? COB_OS_READ | COB_OS_WRITE : COB_OS_WRITE | COB_OS_CREATE | COB_OS_EXCLUSIVE);
    if (fd < 0)
        return false;
    cob_os_close(fd);
    if (!exists)
        cob_os_remove(name);
    return true;
}

/* The status of a file OPEN OUTPUT could not make: 37 when it could not be made (a directory not writable or
 * missing), as a sequential file's OPEN OUTPUT there; 30 when it was made but not written. */
static int32_t creation_status(const char *name)
{
    return cob_os_exists(name) ? COB_STATUS_PERMANENT : COB_STATUS_MODE_DENIED;
}

/* Makes the table and its indexes anew; nothing is emptied before every file is known to be writable. */
static int32_t create_files(cob_rdd_file *f)
{
    const cob_rdd_desc *desc = f->desc;
    bool writable = writable_file(desc->name);
    for (int32_t k = 0; f->indexed && k < desc->key_count; k++)
        writable = writable && writable_file(f->keys[k].index_name);
    if (!writable)
        return COB_STATUS_MODE_DENIED;
    cob_rdd_dbf_field *fields = (cob_rdd_dbf_field *)(void *)f->work;
    for (int32_t i = 0; i < f->table_fields; i++) {
        cob_copy(fields[i].name, f->fields[i].name, COB_DBF_FIELD_NAME);
        fields[i].type = f->fields[i].numeric ? 'N' : 'C';
        fields[i].length = f->fields[i].table_length;
        fields[i].decimals = f->fields[i].numeric && i < desc->field_count ? (uint32_t)cob_rdd_item_scale(&desc->fields[i]) : 0;
    }
    if (!cob_rdd_dbf_create(&f->dbf, desc->name, fields, (uint32_t)f->table_fields))
        return creation_status(desc->name);
    for (int32_t k = 0; f->indexed && k < desc->key_count; k++) {
        char expression[COB_RDD_KEY_MAX + 1];
        cob_rdd_ntx_info info;
        index_info(f, k, expression, &info);
        if (!cob_rdd_ntx_build(f->keys[k].index_name, &info, NULL, NULL, NULL, 0, f->work))
            return creation_status(f->keys[k].index_name);
        if (cob_rdd_ntx_open(f->keys[k].ntx, f->keys[k].index_name, true) != COB_RDD_OPENED)
            return COB_STATUS_PERMANENT;
    }
    return COB_STATUS_OK;
}

/* A part of a table's record: a numeric field, or a run of character fields that follow one another (their bytes are
 * the record's, however a description splits them). */
typedef struct segment {
    bool numeric;
    uint32_t offset;
    uint32_t length;
    uint32_t decimals;
} segment;

static bool is_character(char type)
{
    return type == 'C' || type == 'D' || type == 'L';
}

/* The table's next segment from field *index on; false at the end, or with *ok false on a field of another type or an
 * error reading it. */
static bool table_segment(cob_rdd_file *f, uint32_t *index, segment *s, bool *ok)
{
    cob_rdd_dbf_field field;
    if (*index >= f->dbf.field_count)
        return false;
    if (!cob_rdd_dbf_read_field(&f->dbf, (*index)++, &field) || (!is_character(field.type) && field.type != 'N' && field.type != 'F')) {
        *ok = false;
        return false;
    }
    s->numeric = !is_character(field.type);
    s->offset = field.offset;
    s->length = field.length;
    s->decimals = s->numeric ? field.decimals : 0;
    while (!s->numeric && *index < f->dbf.field_count) {
        if (!cob_rdd_dbf_read_field(&f->dbf, *index, &field)) {
            *ok = false;
            return false;
        }
        if (!is_character(field.type))
            break;
        s->length += field.length;
        (*index)++;
    }
    return true;
}

/* The description's next segment from field *index on: a DISPLAY number, or a run of the fields held as bytes. */
static bool description_segment(const cob_rdd_file *f, int32_t *index, segment *s)
{
    if (*index >= f->table_fields)
        return false;
    const field_map *field = &f->fields[*index];
    s->numeric = field->numeric;
    s->offset = field->table_offset;
    s->length = field->table_length;
    s->decimals = s->numeric && *index < f->desc->field_count ? (uint32_t)cob_rdd_item_scale(&f->desc->fields[*index]) : 0;
    for ((*index)++; !s->numeric && *index < f->table_fields && !f->fields[*index].numeric; (*index)++)
        s->length += f->fields[*index].table_length;
    return true;
}

/* Whether the table holds the description's records: the same numeric fields (width and decimals) at the same places,
 * and character fields over the same bytes between them, however each splits those bytes into fields (COBOL programs
 * describe one file's records with different items). */
static bool same_layout(cob_rdd_file *f)
{
    uint32_t table_index = 0;
    int32_t description_index = 0;
    bool ok = true;
    for (;;) {
        segment a;
        segment b;
        bool more_table = table_segment(f, &table_index, &a, &ok);
        bool more_description = description_segment(f, &description_index, &b);
        if (!ok || more_table != more_description)
            return false;
        if (!more_table)
            return true;
        if (a.numeric != b.numeric || a.offset != b.offset || a.length != b.length || a.decimals != b.decimals)
            return false;
    }
}

/* Whether the index of key k keys its records: its first entry holds the key of its record (an index of another key
 * of the same length does not; an empty index, or one whose first record went, cannot tell). */
static bool keys_its_records(cob_rdd_file *f, int32_t k)
{
    key_map *key = &f->keys[k];
    uint32_t number;
    unsigned char stored[COB_RDD_KEY_MAX];
    int r = cob_rdd_ntx_first(key->ntx, &number);
    if (r <= 0)
        return r == 0;
    /* An entry of a record past the table's end is no entry of this table (a deleted record's is). */
    if (!cob_rdd_ntx_key(key->ntx, stored) || number < 1 || number > f->dbf.records)
        return false;
    int live = load_record(f, number);
    if (live <= 0)
        return live == 0;
    from_table(f, f->table_record, f->old_record);
    make_key(f, k, f->old_record, key->old_key);
    return cob_rdd_compare(stored, key->old_key, key->length) == 0;
}

/* A table xBase wrote, or cobcy before the first column of numeric fields: the numeric fields of an item one column
 * narrower than the description makes them (Str()'s width) hold numbers only.  The field map takes their widths, and
 * the numeric keys of those items the same width; same_layout then compares the rest. */
static void take_table_widths(cob_rdd_file *f)
{
    int32_t d = 0;
    cob_rdd_dbf_field field;
    for (uint32_t t = 0; t < f->dbf.field_count && cob_rdd_dbf_read_field(&f->dbf, t, &field); t++) {
        if (is_character(field.type))
            continue;
        while (d < f->desc->field_count && !f->fields[d].numeric)
            d++;
        if (d == f->desc->field_count)
            break;
        field_map *map = &f->fields[d];
        if (map->first_column && field.length + 1 == map->table_length) {
            map->first_column = false;
            map->table_length = field.length;
            for (int32_t k = 0; f->indexed && k < f->desc->key_count; k++) {
                const cob_rdd_item *key = &f->desc->keys[k].item;
                const cob_rdd_item *item = &f->desc->fields[d];
                if (key->offset == item->offset && key->length == item->length && f->keys[k].numeric)
                    f->keys[k].length = field.length;
            }
        }
        d++;
    }
    uint32_t offset = 1;
    for (int32_t i = 0; i < f->table_fields; i++) {
        f->fields[i].table_offset = offset;
        offset += f->fields[i].table_length;
    }
    f->table_length = offset;
}

/* Opens the indexes of an existing table, checked against the keys: then, when every one that exists matches, makes
 * the missing ones from the table. */
static int32_t open_existing(cob_rdd_file *f)
{
    const cob_rdd_desc *desc = f->desc;
    take_table_widths(f);
    if (f->dbf.record_length != f->table_length || !same_layout(f))
        return COB_STATUS_ATTRIBUTES;
    bool writable = f->mode != COB_OPEN_INPUT;
    bool missing = false;
    for (int32_t k = 0; f->indexed && k < desc->key_count; k++) {
        key_map *key = &f->keys[k];
        int r = cob_rdd_ntx_open(key->ntx, key->index_name, writable);
        if (r == COB_RDD_ABSENT) {
            missing = true;
            continue;
        }
        if (r == COB_RDD_DENIED)
            return COB_STATUS_MODE_DENIED;
        cob_rdd_ntx *x = key->ntx;
        if (r != COB_RDD_OPENED || x->key_length != key->length || x->key_decimals != key->decimals || x->descending ||
            x->condition || (x->unique && !key->unique) || !keys_its_records(f, k))
            return COB_STATUS_ATTRIBUTES;
    }
    for (int32_t k = 0; missing && k < desc->key_count; k++) {
        key_map *key = &f->keys[k];
        if (key->ntx->fd >= 0)
            continue;
        if (!rebuild_index(f, k) || cob_rdd_ntx_open(key->ntx, key->index_name, writable) != COB_RDD_OPENED)
            return COB_STATUS_PERMANENT;
    }
    return COB_STATUS_OK;
}

static int32_t open_files_of(cob_rdd_file *f, int32_t mode)
{
    const cob_rdd_desc *desc = f->desc;
    if (mode == COB_OPEN_OUTPUT)
        return create_files(f);
    int r = cob_rdd_dbf_open(&f->dbf, desc->name, mode != COB_OPEN_INPUT);
    if (r == COB_RDD_ABSENT) {
        if (!desc->optional)
            return COB_STATUS_ABSENT;
        if (mode == COB_OPEN_INPUT) {
            f->absent = true;
            return COB_STATUS_OPTIONAL_ABSENT;
        }
        int32_t status = create_files(f);
        return status == COB_STATUS_OK ? COB_STATUS_OPTIONAL_ABSENT : status;
    }
    if (r == COB_RDD_DENIED)
        return COB_STATUS_MODE_DENIED;
    if (r != COB_RDD_OPENED)
        return COB_STATUS_ATTRIBUTES;
    return open_existing(f);
}

static uint32_t relative_limit(int32_t digits)
{
    uint64_t limit = 1;
    for (int32_t i = 0; i < digits && limit <= UINT32_MAX; i++)
        limit *= 10;
    return digits <= 0 || limit - 1 >= UINT32_MAX ? UINT32_MAX - 1 : (uint32_t)(limit - 1);
}

/* EXTEND: sequential WRITEs go after the last record. */
static int32_t extend(cob_rdd_file *f)
{
    f->relative_written = f->dbf.records;
    if (!f->indexed)
        return COB_STATUS_OK;
    uint32_t number;
    int r = settle(f, f->keys[0].ntx, cob_rdd_ntx_last(f->keys[0].ntx, &number), &number, COB_RDD_PREVIOUS);
    if (r < 0 || (r > 0 && !cob_rdd_ntx_key(f->keys[0].ntx, f->written_key)))
        return COB_STATUS_PERMANENT;
    f->written = r > 0;
    return COB_STATUS_OK;
}

int32_t cob_rdd_open(cob_rdd_file **slot, const cob_rdd_desc *desc, int32_t mode)
{
    if (*slot)
        return COB_STATUS_ALREADY_OPEN;
    check_description(desc);
    uint64_t device;
    uint64_t inode;
    if (cob_os_file_id(desc->name, &device, &inode) == 0)
        for (const cob_rdd_file *other = open_files; other; other = other->next_open)
            if (other->identified && other->device == device && other->inode == inode)
                return COB_STATUS_SHARING;
    carve sizes = { NULL, 0 };
    layout(desc, &sizes);
    carve pieces = { cob_alloc(sizes.used), 0 };
    cob_rdd_file *f = layout(desc, &pieces);
    name_fields(f);
    f->mode = mode;
    f->position = POSITION_FIRST;
    f->relative_max = relative_limit(desc->relative_digits);
    int32_t status = open_files_of(f, mode);
    if (status == COB_STATUS_OK && mode == COB_OPEN_EXTEND)
        status = extend(f);
    if (status != COB_STATUS_OK && status != COB_STATUS_OPTIONAL_ABSENT) {
        bool ok = true;
        close_files(f, &ok);
        cob_free(f);
        return status;
    }
    f->identified = cob_os_file_id(desc->name, &f->device, &f->inode) == 0;
    f->next_open = open_files;
    open_files = f;
    *slot = f;
    return status;
}

int32_t cob_rdd_close(cob_rdd_file **slot)
{
    cob_rdd_file *f = *slot;
    if (!f)
        return COB_STATUS_NOT_OPEN;
    bool ok = true;
    close_files(f, &ok);
    for (cob_rdd_file **link = &open_files; *link; link = &(*link)->next_open)
        if (*link == f) {
            *link = f->next_open;
            break;
        }
    cob_free(f);
    *slot = NULL;
    return ok ? COB_STATUS_OK : COB_STATUS_PERMANENT;
}

int32_t cob_rdd_record_length(const cob_rdd_file *f)
{
    return f ? f->read_length : 0;
}

void cob_rdd_finish(void)
{
    while (open_files) {
        cob_rdd_file *f = open_files;
        cob_rdd_close(&f);
    }
}
