/* Declarations shared by the coblib sources (not part of the interface the
 * generated code uses, which is cob.h). */
#ifndef COB_INTERNAL_H
#define COB_INTERNAL_H

#include "cob.h"
#include "os.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* util.c: memory and characters without the C library. */
size_t cob_strlen(const char *text);
bool cob_in_set(char c, const char *set);
void cob_copy(void *target, const void *source, size_t size);
void cob_fill(void *target, unsigned char value, size_t size);
int cob_memcmp(const void *a, const void *b, size_t size);
/* While a screen driver holds the terminal (term_driver.c): the console's
 * standard output and input go through the screen, and `end` shows the last
 * screen and gives the terminal back (cob_finish calls it first, and a
 * run-time error before its report).  NULL otherwise.  write: text at the
 * screen's cursor, a '\n' ending its line; read_line: a line typed (echoed
 * at the cursor) into `out`, its length, -1 once the input has ended. */
typedef struct cob_terminal_console {
    void (*end)(void);
    void (*write)(const char *text, size_t length);
    int32_t (*read_line)(unsigned char *out, int32_t size);
} cob_terminal_console;
extern const cob_terminal_console *cob_terminal;
/* The buffer of a stream (io.h): of a file, and of the console's input the
 * screen takes over (cob_console_take_input). */
enum { COB_STREAM_BUFFER = 4096 };
/* The console's output buffered so far written out. */
void cob_console_flush(void);
/* The console's input read ahead and not used yet, taken out (at most
 * `size` bytes into `out`): the screen's keys come after it. */
size_t cob_console_take_input(unsigned char *out, size_t size);

/* UTF-8: the bytes of a character its first byte starts (0 for a byte that starts none: a continuation byte, an
 * overlong lead 0xC0 or 0xC1, or 0xF5 and above); a character decoded (`used` its bytes; U+FFFD taking one byte for
 * a byte that starts none, a sequence cut short, an overlong form, a surrogate or a code point past U+10FFFF); a code
 * point encoded (its byte count). */
size_t cob_utf8_length(unsigned char first);
uint32_t cob_utf8_decode(const char *text, size_t length, size_t *used);
size_t cob_utf8_encode(uint32_t ch, char out[4]);
/* An integer's decimal text ('-' first when negative), not terminated: its length, at most COB_INTEGER_TEXT. */
enum { COB_INTEGER_TEXT = 20 };
size_t cob_integer_text(int64_t value, char *out);
/* The `width` low decimal digits of a value, zeros first (a date's or a time's fields). */
void cob_padded_digits(uint64_t value, int32_t width, unsigned char *out);
/* Sorts `order` (`count` indices) by `compare` (<0, 0 or >0 for the things two indices stand for), equal ones keeping
 * their order: a bottom-up merge sort, `work` holding `count` indices too. */
typedef int (*cob_index_compare)(const void *context, uint32_t a, uint32_t b);
void cob_merge_sort(uint32_t *order, uint32_t *work, uint32_t count, cob_index_compare compare, const void *context);

/* Room for `count` elements of `size` bytes in *buffer (*capacity elements): kept when large enough, else replaced by
 * one of at least twice the capacity, its first `kept` bytes copied (0: the old buffer is freed first).  Growing by
 * doubling keeps the copies' cost linear in the final size.  False without memory. */
bool cob_reserve(void **buffer, size_t *capacity, size_t count, size_t size, size_t kept);

/* Allocation that cannot fail: a run-time error ends the program instead. */
void *cob_alloc(size_t size);
void cob_free(void *memory);
static inline bool cob_is_digit(int c)
{
    return c >= '0' && c <= '9';
}
static inline int cob_to_upper(int c)
{
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}
static inline int cob_to_lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

/* Whether a file open in `mode` (enum cob_open_mode) is read: INPUT and I-O. */
static inline bool cob_mode_reads(int32_t mode)
{
    return mode == COB_OPEN_INPUT || mode == COB_OPEN_IO;
}

/* file.c: fatal errors flush the open files first. */
_Noreturn void cob_runtime_error(const char *message);
_Noreturn void cob_runtime_error_name(const char *before, const char *name, const char *after);

/* Little-endian and big-endian encoding of binary data. */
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

static inline void cob_put_le64(unsigned char *out, uint64_t value)
{
    cob_put_le32(out, (uint32_t)value);
    cob_put_le32(out + 4, (uint32_t)(value >> 32));
}

static inline uint64_t cob_get_le64(const unsigned char *in)
{
    return (uint64_t)cob_get_le32(in) | (uint64_t)cob_get_le32(in + 4) << 32;
}

static inline void cob_put_be32(unsigned char *out, uint32_t value)
{
    out[0] = (unsigned char)(value >> 24);
    out[1] = (unsigned char)(value >> 16);
    out[2] = (unsigned char)(value >> 8);
    out[3] = (unsigned char)value;
}

static inline uint32_t cob_get_be32(const unsigned char *in)
{
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) | ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

/* Field categories. */
static inline bool cob_type_is_numeric(int type)
{
    return type >= COB_TYPE_NUMERIC_DISPLAY && type <= COB_TYPE_NUMERIC_DECIMAL;
}

/* numeric.c: numeric text (a MOVE of an alphanumeric item to a numeric one,
 * a numeric ACCEPT, NUMVAL): leading and trailing blanks, a sign before or
 * after the digits (+, -, CR, DB), digits with one decimal point ('.', or
 * ',' when decimal_comma).  Other characters are skipped.  The value is
 * exact to COB_DECIMAL_PRECISION digits. */
void cob_decimal_from_text(cob_decimal *d, const unsigned char *text, int32_t length, int32_t decimal_comma);
/* What DISPLAY prints for a numeric item whose usage is not DISPLAY, a
 * numeric intermediate (decimal or double) or a pointer: at most
 * COB_DISPLAY_TEXT_MAX bytes; returns the length. */
enum { COB_DISPLAY_TEXT_MAX = 64 };
int32_t cob_display_text(const cob_field *field, unsigned char *out);

/* calendar.c: the proleptic Gregorian calendar.  Days since 1970-01-01, and
 * back; whether a date is a day of the years the date functions take. */
enum { COB_DATE_FIRST_YEAR = 1601, COB_DATE_LAST_YEAR = 9999 };
int64_t cob_days_from_civil(int year, int month, int day);
void cob_civil_from_days(int64_t days, int *year, int *month, int *day);
bool cob_valid_date(int64_t year, int64_t month, int64_t day);

/* The sizes of a dBASE III table's header, of a field descriptor and of a
 * field name with its NUL (rdd_dbf.c). */
enum { COB_DBF_HEADER_SIZE = 32, COB_DBF_FIELD_SIZE = 32, COB_DBF_FIELD_NAME = 11 };

#endif
