/* Declarations shared by the coblib sources (not part of the interface the
 * generated code uses, which is cob.h). */
#ifndef COB_INTERNAL_H
#define COB_INTERNAL_H

#include "cob.h"
#include "os.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

size_t cob_strlen(const char *text);
bool cob_in_set(char c, const char *set);
/* The C locale's isspace. */
bool cob_is_blank(char c);
void cob_copy(void *target, const void *source, size_t size);
void cob_fill(void *target, unsigned char value, size_t size);
/* Allocation that cannot fail: a run-time error ends the program instead. */
void *cob_alloc(size_t size);
/* Reports a fatal run-time error on standard error ("Runtime error:" and
 * the message, or before + name + after) and ends the program with status 1. */
_Noreturn void cob_runtime_error(const char *message);
_Noreturn void cob_runtime_error_name(const char *before, const char *name, const char *after);

/* Little-endian encoding of the binary file formats. */
static inline void cob_put_le16(unsigned char *out, uint16_t value)
{
    out[0] = (unsigned char)value;
    out[1] = (unsigned char)(value >> 8);
}

static inline void cob_put_le32(unsigned char *out, uint32_t value)
{
    out[0] = (unsigned char)value;
    out[1] = (unsigned char)(value >> 8);
    out[2] = (unsigned char)(value >> 16);
    out[3] = (unsigned char)(value >> 24);
}

static inline uint16_t cob_get_le16(const unsigned char *in)
{
    return (uint16_t)(in[0] | (in[1] << 8));
}

static inline uint32_t cob_get_le32(const unsigned char *in)
{
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

/* Numeric editing (edit.c).  The output has one character per printed
 * picture character (all but 'v' and 'p'); returns its length.  `out` holds
 * COB_NUMERIC_PICTURE_MAX bytes; a longer picture is a run-time error. */
int32_t cob_edit_int(char *out, int64_t value, const char *picture);
int32_t cob_edit_float(char *out, double value, const char *picture);
/* printf("%*.*f", width, precision, value) into `out` (capacity bytes, the
 * result NUL-terminated); returns its length, or -1 if it does not fit. */
int32_t cob_format_fixed(char *out, size_t capacity, double value, unsigned width, unsigned precision);
/* 10^digits, exact up to 10^COB_EXACT_POWER_MAX (5^22 < 2^53). */
enum { COB_EXACT_POWER_MAX = 22 };
double cob_power_of_ten(int32_t digits);

/* `value` with the decimal digit `digit` appended, the last
 * COB_INTEGER_DIGITS_MAX digits kept (as an integer item keeps them). */
static inline uint64_t cob_append_digit(uint64_t value, char digit)
{
    return (value * 10 + (uint64_t)(digit - '0')) % (uint64_t)cob_power_of_ten(COB_INTEGER_DIGITS_MAX);
}
int64_t cob_parse_int(const char *text, int32_t length);
double cob_parse_float(const char *text, int32_t length);

/* Days since 1970-01-01 of a proleptic Gregorian date, and back. */
int64_t cob_days_from_civil(int year, int month, int day);
void cob_civil_from_days(int64_t days, int *year, int *month, int *day);

/* Relative and indexed data files: dBASE III format (dbf.c). */
enum { COB_DBF_HEADER_SIZE = 32, COB_DBF_FIELD_SIZE = 32, COB_DBF_FIELD_NAME = 11 };

typedef struct cob_dbf {
    int fd;
    uint32_t records;
    uint16_t header_length;
    uint16_t record_length;
} cob_dbf;

/* The header of a file with `records` records, `fields` fields and the
 * given record length (status byte included), dated year/month/day. */
void cob_dbf_encode_header(unsigned char *out, uint32_t records, unsigned fields, uint16_t record_length,
                           int year, int month, int day);
/* Parses a record signature into 32-byte field descriptors (`out` may be
 * NULL to count them); returns the field count, -1 when malformed, and the
 * record length (status byte included) in *record_length. */
int cob_dbf_encode_fields(unsigned char *out, const char *signature, uint32_t *record_length);
bool cob_dbf_create(cob_dbf *dbf, const char *name, const char *signature);
bool cob_dbf_open(cob_dbf *dbf, const char *name, bool writable);
bool cob_dbf_read(cob_dbf *dbf, uint32_t index, unsigned char *record);
/* Writes record `index`; index == records appends one. */
bool cob_dbf_write(cob_dbf *dbf, uint32_t index, const unsigned char *record);
void cob_dbf_close(cob_dbf *dbf);

/* The key index of an indexed file (index.c): fixed-length keys mapped to
 * record numbers, sorted by key bytes. */
typedef struct cob_index {
    const char *name;
    int32_t key_length;
    uint32_t count;
    uint32_t capacity;
    unsigned char *entries;
    bool changed;
} cob_index;

enum { COB_INDEX_HEADER_SIZE = 16 };

bool cob_index_load(cob_index *index, const char *name);
void cob_index_create(cob_index *index, const char *name);
/* The record number of `key`, or -1. */
int64_t cob_index_lookup(const cob_index *index, const unsigned char *key, int32_t key_length);
/* false when the key is already present. */
bool cob_index_insert(cob_index *index, const unsigned char *key, int32_t key_length, uint32_t record);
bool cob_index_save(cob_index *index);
void cob_index_free(cob_index *index);
/* The encoded file image (header and entries): its size, and the bytes in
 * `out` when it is not NULL. */
size_t cob_index_encode(const cob_index *index, unsigned char *out);
bool cob_index_decode(cob_index *index, const unsigned char *image, size_t size);

#endif
