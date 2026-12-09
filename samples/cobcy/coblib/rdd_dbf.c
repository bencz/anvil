/* dBASE III tables as Clipper writes them, ported from the xbase runtime (runtime/src/rdd/dbf.c).  Every binary field
 * is little-endian:
 *
 *   header, 32 bytes: 0 version (0x03), 1-3 the date of the last update (the year's last two digits, as Clipper
 *     writes them; month, day), 4-7 the record count, 8-9 the header's length, 10-11 the record's length, the rest 0;
 *   a 32-byte descriptor per field: 0-10 the name (NUL-padded), 11 the type, 16 the length, 17 the decimals (a
 *     character field's length takes both bytes, the decimals byte its high byte), the rest zero;
 *   0x0D and 0x00 after the descriptors (the header's length counts both);
 *   the records, each a deletion flag (' ' or '*') and the fields' text, back to back;
 *   0x1A after the last record. */
#include "rdd_internal.h"

enum {
    DBF_VERSION = 0x03,
    DBF_VERSION_MEMO = 0x83,
    DBF_UPDATED = 1,
    DBF_COUNT = 4,
    /* The date and the count: what an append changes. */
    DBF_STAMP = 7,
    DBF_HEADER_LENGTH = 8,
    DBF_RECORD_LENGTH = 10,
    DBF_FIELDS_END = 0x0D,
    DBF_EOF = 0x1A,
    /* The bytes of copies of a record an append writes at once. */
    APPEND_CHUNK = 4096,
    DBF_TYPE = 11,
    DBF_LENGTH = 16,
    DBF_DECIMALS = 17,
    DBF_MAX_NUMBER = 255,
    DBF_DATE = 8,
    /* The header keeps the year's last two digits (the year modulo this), as Clipper writes it. */
    DBF_TWO_DIGITS = 100
};

static uint32_t writes_to_failure;

void cob_rdd_test_fail_write(uint32_t count)
{
    writes_to_failure = count;
}

bool cob_rdd_write_at(int fd, int64_t offset, const void *data, size_t size)
{
    if (writes_to_failure && --writes_to_failure == 0)
        return false;
    return cob_os_seek(fd, offset, COB_OS_SEEK_SET) == offset && cob_os_write(fd, data, size) == (int64_t)size;
}

bool cob_rdd_read_at(int fd, int64_t offset, void *data, size_t size)
{
    return cob_os_seek(fd, offset, COB_OS_SEEK_SET) == offset && cob_os_read(fd, data, size) == (int64_t)size;
}

static void put_date(unsigned char *out, int year, int month, int day)
{
    out[0] = (unsigned char)(year % DBF_TWO_DIGITS);
    out[1] = (unsigned char)month;
    out[2] = (unsigned char)day;
}

static void put_today(unsigned char *out)
{
    cob_os_time now;
    cob_os_local_time(&now);
    put_date(out, now.year, now.month, now.day);
}

bool cob_rdd_dbf_field_fits(char type, uint32_t length, uint32_t decimals)
{
    switch (type) {
    case 'C':
        return length >= 1 && length <= UINT16_MAX && decimals == 0;
    case 'N':
    case 'F':
        return length >= 1 && length <= DBF_MAX_NUMBER && (decimals == 0 || decimals + 1 < length);
    case 'D':
        return length == DBF_DATE && decimals == 0;
    case 'L':
        return length == 1 && decimals == 0;
    default:
        return false;
    }
}

bool cob_rdd_dbf_size_fits(uint32_t count, uint64_t record_length)
{
    return count > 0 && COB_DBF_HEADER_SIZE + (uint64_t)count * COB_DBF_FIELD_SIZE + 2 <= UINT16_MAX && record_length <= UINT16_MAX;
}

uint32_t cob_rdd_dbf_encode_header(unsigned char *out, const cob_rdd_dbf_field *fields, uint32_t count, int year,
                                   int month, int day, uint32_t *record_length)
{
    uint64_t length = 1;
    for (uint32_t k = 0; k < count; k++) {
        const cob_rdd_dbf_field *field = &fields[k];
        if (!cob_rdd_dbf_field_fits(field->type, field->length, field->decimals))
            return 0;
        length += field->length;
    }
    if (!cob_rdd_dbf_size_fits(count, length))
        return 0;
    size_t header_length = COB_DBF_HEADER_SIZE + (size_t)count * COB_DBF_FIELD_SIZE + 2;
    cob_fill(out, 0, COB_DBF_HEADER_SIZE);
    out[0] = DBF_VERSION;
    put_date(out + DBF_UPDATED, year, month, day);
    cob_put_le16(out + DBF_HEADER_LENGTH, (uint16_t)header_length);
    cob_put_le16(out + DBF_RECORD_LENGTH, (uint16_t)length);
    *record_length = (uint32_t)length;
    return (uint32_t)header_length;
}

void cob_rdd_dbf_encode_field(unsigned char *out, const cob_rdd_dbf_field *field)
{
    cob_fill(out, 0, COB_DBF_FIELD_SIZE);
    for (size_t i = 0; i < COB_DBF_FIELD_NAME - 1 && field->name[i]; i++)
        out[i] = (unsigned char)field->name[i];
    out[DBF_TYPE] = (unsigned char)field->type;
    if (field->type == 'C') {
        cob_put_le16(out + DBF_LENGTH, (uint16_t)field->length);
    } else {
        out[DBF_LENGTH] = (unsigned char)field->length;
        out[DBF_DECIMALS] = (unsigned char)field->decimals;
    }
}

bool cob_rdd_dbf_create(cob_rdd_dbf *dbf, const char *name, const cob_rdd_dbf_field *fields, uint32_t count)
{
    cob_os_time now;
    cob_os_local_time(&now);
    unsigned char bytes[COB_DBF_FIELD_SIZE];
    uint32_t record_length = 0;
    uint32_t header_length = cob_rdd_dbf_encode_header(bytes, fields, count, now.year, now.month, now.day, &record_length);
    dbf->fd = header_length ? cob_os_open(name, COB_OS_READ | COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE) : -1;
    bool ok = dbf->fd >= 0 && cob_rdd_write_at(dbf->fd, 0, bytes, COB_DBF_HEADER_SIZE);
    for (uint32_t k = 0; ok && k < count; k++) {
        cob_rdd_dbf_encode_field(bytes, &fields[k]);
        ok = cob_os_write(dbf->fd, bytes, COB_DBF_FIELD_SIZE) == COB_DBF_FIELD_SIZE;
    }
    static const unsigned char end[3] = { DBF_FIELDS_END, 0, DBF_EOF };
    ok = ok && cob_os_write(dbf->fd, end, sizeof end) == (int64_t)sizeof end;
    if (!ok) {
        if (dbf->fd >= 0)
            cob_os_close(dbf->fd);
        dbf->fd = -1;
        return false;
    }
    dbf->writable = true;
    dbf->changed = false;
    dbf->records = 0;
    dbf->header_length = header_length;
    dbf->record_length = record_length;
    dbf->field_count = count;
    dbf->next_field = 0;
    dbf->next_offset = 1;
    return true;
}

int cob_rdd_dbf_open(cob_rdd_dbf *dbf, const char *name, bool writable)
{
    dbf->fd = cob_os_open(name, writable ? COB_OS_READ | COB_OS_WRITE : COB_OS_READ);
    if (dbf->fd < 0)
        return cob_os_exists(name) ? COB_RDD_DENIED : COB_RDD_ABSENT;
    unsigned char header[COB_DBF_HEADER_SIZE];
    bool ok = cob_rdd_read_at(dbf->fd, 0, header, sizeof header) && (header[0] == DBF_VERSION || header[0] == DBF_VERSION_MEMO);
    dbf->writable = writable;
    dbf->changed = false;
    dbf->records = cob_get_le32(header + DBF_COUNT);
    dbf->header_length = cob_get_le16(header + DBF_HEADER_LENGTH);
    dbf->record_length = cob_get_le16(header + DBF_RECORD_LENGTH);
    dbf->field_count = 0;
    dbf->next_field = 0;
    dbf->next_offset = 1;
    if (ok && (dbf->header_length < COB_DBF_HEADER_SIZE + 1 || dbf->record_length < 1))
        ok = false;
    /* The descriptors end at 0x0D (dBASE writes it alone, Clipper with a 0x00 after it) or at the header's end. */
    for (uint32_t at = COB_DBF_HEADER_SIZE; ok && at + COB_DBF_FIELD_SIZE <= dbf->header_length; at += COB_DBF_FIELD_SIZE) {
        unsigned char first;
        ok = cob_rdd_read_at(dbf->fd, at, &first, 1);
        if (!ok || first == DBF_FIELDS_END)
            break;
        dbf->field_count++;
    }
    if (!ok || dbf->field_count == 0) {
        cob_os_close(dbf->fd);
        dbf->fd = -1;
        return COB_RDD_INVALID;
    }
    return COB_RDD_OPENED;
}

/* The field descriptor at `index`, its offset left out. */
static bool read_descriptor(cob_rdd_dbf *dbf, uint32_t index, cob_rdd_dbf_field *field)
{
    unsigned char d[COB_DBF_FIELD_SIZE];
    if (index >= dbf->field_count || !cob_rdd_read_at(dbf->fd, COB_DBF_HEADER_SIZE + (int64_t)index * COB_DBF_FIELD_SIZE, d, sizeof d))
        return false;
    for (size_t i = 0; i < COB_DBF_FIELD_NAME; i++)
        field->name[i] = i + 1 < COB_DBF_FIELD_NAME ? (char)d[i] : '\0';
    field->type = (char)d[DBF_TYPE];
    field->length = field->type == 'C' ? cob_get_le16(d + DBF_LENGTH) : d[DBF_LENGTH];
    field->decimals = field->type == 'C' ? 0 : d[DBF_DECIMALS];
    return true;
}

bool cob_rdd_dbf_read_field(cob_rdd_dbf *dbf, uint32_t index, cob_rdd_dbf_field *field)
{
    /* The offset is the lengths of the fields before it: read on from the last field read, or from the first. */
    if (dbf->next_field > 0 && index == dbf->next_field - 1) {
        *field = dbf->last;
        return true;
    }
    if (index < dbf->next_field) {
        dbf->next_field = 0;
        dbf->next_offset = 1;
    }
    while (dbf->next_field < index) {
        if (!read_descriptor(dbf, dbf->next_field, field))
            return false;
        dbf->next_offset += field->length;
        dbf->next_field++;
    }
    if (!read_descriptor(dbf, index, field))
        return false;
    field->offset = dbf->next_offset;
    dbf->next_field = index + 1;
    dbf->next_offset += field->length;
    dbf->last = *field;
    return true;
}

static int64_t record_position(const cob_rdd_dbf *dbf, uint32_t number)
{
    return (int64_t)dbf->header_length + (int64_t)(number - 1) * dbf->record_length;
}

bool cob_rdd_dbf_read(cob_rdd_dbf *dbf, uint32_t number, unsigned char *record)
{
    return number >= 1 && number <= dbf->records && cob_rdd_read_at(dbf->fd, record_position(dbf, number), record, dbf->record_length);
}

bool cob_rdd_dbf_write(cob_rdd_dbf *dbf, uint32_t number, const unsigned char *record)
{
    if (number < 1 || number > dbf->records || !cob_rdd_write_at(dbf->fd, record_position(dbf, number), record, dbf->record_length))
        return false;
    dbf->changed = true;
    return true;
}

static bool write_stamp(cob_rdd_dbf *dbf)
{
    unsigned char stamp[DBF_STAMP];
    put_today(stamp);
    cob_put_le32(stamp + DBF_COUNT - DBF_UPDATED, dbf->records);
    return cob_rdd_write_at(dbf->fd, DBF_UPDATED, stamp, sizeof stamp);
}

bool cob_rdd_dbf_append_copies(cob_rdd_dbf *dbf, const unsigned char *record, uint32_t count)
{
    if (count > UINT32_MAX - dbf->records)
        return false;
    /* Copies of a short record go out a chunk at a time. */
    unsigned char chunk[APPEND_CHUNK];
    uint32_t per_chunk = dbf->record_length <= sizeof chunk ? (uint32_t)(sizeof chunk / dbf->record_length) : 1;
    const unsigned char *data = per_chunk > 1 ? chunk : record;
    for (uint32_t i = 0; per_chunk > 1 && i < per_chunk; i++)
        cob_copy(chunk + (size_t)i * dbf->record_length, record, dbf->record_length);
    int64_t position = record_position(dbf, dbf->records + 1);
    for (uint32_t left = count; left > 0;) {
        uint32_t n = left < per_chunk ? left : per_chunk;
        size_t size = (size_t)n * dbf->record_length;
        if (!cob_rdd_write_at(dbf->fd, position, data, size))
            return false;
        position += (int64_t)size;
        left -= n;
    }
    unsigned char end = DBF_EOF;
    if (!cob_rdd_write_at(dbf->fd, position, &end, 1))
        return false;
    dbf->records += count;
    dbf->changed = true;
    return write_stamp(dbf);
}

bool cob_rdd_dbf_truncate(cob_rdd_dbf *dbf, uint32_t records)
{
    if (records > dbf->records)
        return false;
    unsigned char end = DBF_EOF;
    dbf->records = records;
    dbf->changed = true;
    return cob_rdd_write_at(dbf->fd, record_position(dbf, records + 1), &end, 1) && write_stamp(dbf);
}

bool cob_rdd_dbf_append(cob_rdd_dbf *dbf, const unsigned char *record)
{
    return cob_rdd_dbf_append_copies(dbf, record, 1);
}

bool cob_rdd_dbf_set_deleted(cob_rdd_dbf *dbf, uint32_t number, bool deleted)
{
    unsigned char flag = deleted ? COB_RDD_DELETED : COB_RDD_LIVE;
    if (number < 1 || number > dbf->records || !cob_rdd_write_at(dbf->fd, record_position(dbf, number), &flag, 1))
        return false;
    dbf->changed = true;
    return true;
}

bool cob_rdd_dbf_flush(cob_rdd_dbf *dbf)
{
    if (!dbf->changed)
        return true;
    if (!write_stamp(dbf))
        return false;
    dbf->changed = false;
    return true;
}

bool cob_rdd_dbf_close(cob_rdd_dbf *dbf)
{
    if (dbf->fd < 0)
        return true;
    bool ok = !dbf->writable || cob_rdd_dbf_flush(dbf);
    if (cob_os_close(dbf->fd) != 0)
        ok = false;
    dbf->fd = -1;
    return ok;
}
