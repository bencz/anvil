/* Relative and indexed files are dBASE III data files: a 32-byte header, one
 * 32-byte descriptor per field, a 0x0D terminator, then fixed-length
 * records, each a status byte (' ' live, '*' deleted) and the fields' text.
 * Every multi-byte number is little-endian, written byte by byte, so the
 * files are the same on every host. */
#include "cob_internal.h"

enum {
    DBF_VERSION = 0x03,
    DBF_VERSION_MEMO = 0x83,
    DBF_HEADER_END = 0x0D,
    DBF_YEAR_BASE = 1900,
    DBF_MAX_FIELD_LENGTH = 255
};

void cob_dbf_encode_header(unsigned char *out, uint32_t records, unsigned fields, uint16_t record_length,
                           int year, int month, int day)
{
    cob_fill(out, 0, COB_DBF_HEADER_SIZE);
    out[0] = DBF_VERSION;
    out[1] = (unsigned char)(year - DBF_YEAR_BASE);
    out[2] = (unsigned char)month;
    out[3] = (unsigned char)day;
    cob_put_le32(out + 4, records);
    cob_put_le16(out + 8, (uint16_t)(COB_DBF_HEADER_SIZE + fields * COB_DBF_FIELD_SIZE + 1));
    cob_put_le16(out + 10, record_length);
}

static const char *next_token(const char *text, const char **start, size_t *length)
{
    while (*text == ' ')
        text++;
    *start = text;
    while (*text && *text != ' ')
        text++;
    *length = (size_t)(text - *start);
    return text;
}

static bool token_number(const char *token, size_t length, unsigned *value)
{
    if (length == 0)
        return false;
    *value = 0;
    for (size_t i = 0; i < length; i++) {
        if (token[i] < '0' || token[i] > '9' || *value > 100000)
            return false;
        *value = *value * 10 + (unsigned)(token[i] - '0');
    }
    return true;
}

int cob_dbf_encode_fields(unsigned char *out, const char *signature, uint32_t *record_length)
{
    int fields = 0;
    uint32_t length = 1;
    const char *cursor = signature;
    for (;;) {
        const char *name;
        size_t name_length;
        cursor = next_token(cursor, &name, &name_length);
        if (name_length == 0)
            break;
        const char *type;
        const char *size;
        const char *decimals;
        size_t type_length;
        size_t size_length;
        size_t decimals_length;
        cursor = next_token(cursor, &type, &type_length);
        cursor = next_token(cursor, &size, &size_length);
        cursor = next_token(cursor, &decimals, &decimals_length);
        unsigned field_length;
        unsigned field_decimals;
        if (type_length != 1 || (*type != 'C' && *type != 'N') || !token_number(size, size_length, &field_length) ||
            field_length == 0 || field_length > DBF_MAX_FIELD_LENGTH ||
            !token_number(decimals, decimals_length, &field_decimals) || field_decimals > field_length)
            return -1;
        if (out) {
            unsigned char *descriptor = out + (size_t)fields * COB_DBF_FIELD_SIZE;
            cob_fill(descriptor, 0, COB_DBF_FIELD_SIZE);
            size_t copied = name_length < COB_DBF_FIELD_NAME - 1 ? name_length : COB_DBF_FIELD_NAME - 1;
            cob_copy(descriptor, name, copied);
            descriptor[COB_DBF_FIELD_NAME] = (unsigned char)*type;
            descriptor[16] = (unsigned char)field_length;
            descriptor[17] = (unsigned char)field_decimals;
        }
        length += field_length;
        fields++;
    }
    if (length > UINT16_MAX)
        return -1;
    *record_length = length;
    return fields;
}

static bool write_all(int fd, const void *data, size_t size)
{
    return cob_os_write(fd, data, size) == (int64_t)size;
}

static bool read_all(int fd, void *data, size_t size)
{
    return cob_os_read(fd, data, size) == (int64_t)size;
}

static bool write_header(cob_dbf *dbf, unsigned fields)
{
    cob_os_time now;
    cob_os_local_time(&now);
    unsigned char header[COB_DBF_HEADER_SIZE];
    cob_dbf_encode_header(header, dbf->records, fields, dbf->record_length, now.year, now.month, now.day);
    return cob_os_seek(dbf->fd, 0, COB_OS_SEEK_SET) == 0 && write_all(dbf->fd, header, sizeof header);
}

bool cob_dbf_create(cob_dbf *dbf, const char *name, const char *signature)
{
    uint32_t record_length;
    int fields = cob_dbf_encode_fields(NULL, signature, &record_length);
    if (fields <= 0)
        return false;
    size_t descriptors_size = (size_t)fields * COB_DBF_FIELD_SIZE;
    unsigned char *descriptors = cob_alloc(descriptors_size + 1);
    cob_dbf_encode_fields(descriptors, signature, &record_length);
    descriptors[descriptors_size] = DBF_HEADER_END;

    dbf->fd = cob_os_open(name, COB_OS_READ | COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    dbf->records = 0;
    dbf->record_length = (uint16_t)record_length;
    dbf->header_length = (uint16_t)(COB_DBF_HEADER_SIZE + descriptors_size + 1);
    bool ok = dbf->fd >= 0 && write_header(dbf, (unsigned)fields) && write_all(dbf->fd, descriptors, descriptors_size + 1);
    cob_os_free(descriptors);
    if (!ok && dbf->fd >= 0) {
        cob_os_close(dbf->fd);
        dbf->fd = -1;
    }
    return ok;
}

bool cob_dbf_open(cob_dbf *dbf, const char *name, bool writable)
{
    dbf->fd = cob_os_open(name, writable ? COB_OS_READ | COB_OS_WRITE : COB_OS_READ);
    if (dbf->fd < 0)
        return false;
    unsigned char header[COB_DBF_HEADER_SIZE];
    if (!read_all(dbf->fd, header, sizeof header) || (header[0] != DBF_VERSION && header[0] != DBF_VERSION_MEMO)) {
        cob_os_close(dbf->fd);
        dbf->fd = -1;
        return false;
    }
    dbf->records = cob_get_le32(header + 4);
    dbf->header_length = cob_get_le16(header + 8);
    dbf->record_length = cob_get_le16(header + 10);
    if (dbf->header_length <= COB_DBF_HEADER_SIZE || dbf->record_length == 0) {
        cob_dbf_close(dbf);
        return false;
    }
    return true;
}

static int64_t record_offset(const cob_dbf *dbf, uint32_t index)
{
    return (int64_t)dbf->header_length + (int64_t)index * dbf->record_length;
}

bool cob_dbf_read(cob_dbf *dbf, uint32_t index, unsigned char *record)
{
    return index < dbf->records && cob_os_seek(dbf->fd, record_offset(dbf, index), COB_OS_SEEK_SET) >= 0 &&
           read_all(dbf->fd, record, dbf->record_length);
}

bool cob_dbf_write(cob_dbf *dbf, uint32_t index, const unsigned char *record)
{
    if (index > dbf->records || cob_os_seek(dbf->fd, record_offset(dbf, index), COB_OS_SEEK_SET) < 0 ||
        !write_all(dbf->fd, record, dbf->record_length))
        return false;
    if (index < dbf->records)
        return true;
    dbf->records++;
    unsigned char count[4];
    cob_put_le32(count, dbf->records);
    return cob_os_seek(dbf->fd, 4, COB_OS_SEEK_SET) == 4 && write_all(dbf->fd, count, sizeof count);
}

void cob_dbf_close(cob_dbf *dbf)
{
    if (dbf->fd >= 0)
        cob_os_close(dbf->fd);
    dbf->fd = -1;
}
