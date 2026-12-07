/* Cobcy run-time library: the interface the code cobcy generates calls.
 *
 * Every entry point uses fixed-width types only (int32_t, int64_t, double,
 * pointers), so its C signature is the same on every target and the compiler
 * declares it with the matching ANVIL function type (src/runtime.c keeps the
 * two in step).  Numeric data items live in program storage as int64_t or
 * double in the target's own byte order; the library reads and writes them
 * only through those types.  The binary file formats (relative and indexed
 * files) are encoded little-endian byte by byte, whatever the host order.
 *
 * Pictures are the expanded, lowercase PICTURE strings ("9,999v99", never
 * "9(4)"), NUL-terminated.  Alphanumeric items are passed as a pointer and a
 * length; they are not NUL-terminated, but a NUL byte inside an item ends its
 * displayed text (storage the program never wrote is zero). */
#ifndef COB_H
#define COB_H

#include <stdint.h>

typedef struct cob_file cob_file;

/* The longest numeric picture the library edits; the compiler rejects
 * longer ones. */
enum { COB_NUMERIC_PICTURE_MAX = 128 };

/* The digits an integer item holds (an int64_t holds every 18-digit
 * number); the compiler warns about longer integer pictures. */
enum { COB_INTEGER_DIGITS_MAX = 18 };

/* The picture's insertion characters: every other picture character is a
 * position of the item (the item's size counts them, READ fills them). */
#define COB_INSERTION_CHARACTERS ".,/b0"

/* A numeric picture's floating insertion character: '+', '-' or '$'
 * written twice or more before the decimal point ('\0' for none). */
static inline char cob_picture_floating(const char *picture)
{
    unsigned plus = 0, minus = 0, dollar = 0;
    for (const char *p = picture; *p && *p != '.' && *p != 'v'; p++) {
        plus += *p == '+';
        minus += *p == '-';
        dollar += *p == '$';
    }
    return plus >= 2 ? '+' : minus >= 2 ? '-' : dollar >= 2 ? '$' : '\0';
}

/* A walk over a numeric picture's characters in order, telling which hold a
 * digit: '9', 'z', '*' and the floating insertion character but its first
 * occurrence ('0' is an insertion); '.' or 'v' marks the decimal point.
 * One rule for the compiler, editing and reading. */
typedef struct {
    char floating;
    int point;
    int floating_seen;
} cob_picture_walk;

static inline cob_picture_walk cob_picture_walk_start(const char *picture)
{
    cob_picture_walk walk = {cob_picture_floating(picture), 0, 0};
    return walk;
}

/* Whether `c`, the walk's next picture character, holds a digit. */
static inline int cob_picture_digit(cob_picture_walk *walk, char c)
{
    int digit = c == '9' || c == 'z' || c == '*';
    if (c == walk->floating && !walk->point) {
        digit = walk->floating_seen;
        walk->floating_seen = 1;
    }
    if (c == '.' || c == 'v')
        walk->point = 1;
    return digit;
}

/* A numeric picture's digit positions before and after its decimal point,
 * and whether it holds a sign ('s', '+', '-', "cr" or "db"). */
typedef struct {
    uint32_t before;
    uint32_t after;
    int is_signed;
} cob_picture_digits;

static inline cob_picture_digits cob_picture_scan(const char *picture)
{
    cob_picture_digits digits = {0, 0, 0};
    cob_picture_walk walk = cob_picture_walk_start(picture);
    for (const char *p = picture; *p; p++) {
        char c = *p;
        if (cob_picture_digit(&walk, c)) {
            if (walk.point)
                digits.after++;
            else
                digits.before++;
        }
        if (c == 's' || c == '+' || c == '-' || (c == 'c' && p[1] == 'r') || (c == 'd' && p[1] == 'b'))
            digits.is_signed = 1;
    }
    return digits;
}

enum cob_organization {
    COB_ORG_SEQUENTIAL = 0,
    COB_ORG_LINE_SEQUENTIAL = 1,
    COB_ORG_RELATIVE = 2,
    COB_ORG_INDEXED = 3
};

enum cob_access {
    COB_ACCESS_SEQUENTIAL = 0,
    COB_ACCESS_RANDOM = 1,
    COB_ACCESS_DYNAMIC = 2
};

enum cob_open_mode {
    COB_OPEN_INPUT = 0,
    COB_OPEN_OUTPUT = 1,
    COB_OPEN_EXTEND = 2,
    COB_OPEN_IO = 3
};

enum cob_alphabetic_class {
    COB_ALPHABETIC = 0,
    COB_ALPHABETIC_LOWER = 1,
    COB_ALPHABETIC_UPPER = 2
};

/* The static description of a file (its SELECT and FD entries), a constant
 * the compiler emits once per file.  record_signature lists each field of
 * the record as "name type length decimals" (type C or N), separated by
 * spaces; relative and indexed files describe their fields in the header
 * with it.  print_command, when not NULL or empty, runs as "command name"
 * after the file is closed, and the file is removed when the command
 * succeeds (a printer spool). */
typedef struct cob_file_desc {
    const char *name;
    const char *index_name;
    const char *record_signature;
    const char *print_command;
    int32_t organization;
    int32_t access;
} cob_file_desc;

/* Flushes the console and closes every open file; the generated main calls
 * it before it returns. */
void cob_finish(void);
/* STOP RUN: cob_finish, then the end of the program with status 0. */
_Noreturn void cob_stop_run(void);

/* The console: standard input for reads, standard output for writes. */
cob_file *cob_console(void);

void cob_write_text(cob_file *file, const char *text, int32_t length);
void cob_write_alnum(cob_file *file, const char *data, int32_t length, const char *picture);
void cob_write_int(cob_file *file, int64_t value, const char *picture);
void cob_write_float(cob_file *file, double value, const char *picture);
void cob_read_alnum(cob_file *file, char *data, int32_t length, const char *picture);
void cob_read_int(cob_file *file, int64_t *value, const char *picture);
void cob_read_float(cob_file *file, double *value, const char *picture);
/* ACCEPT of a numeric item: one console line, read as a MOVE reads text. */
void cob_accept_int(int64_t *value, const char *picture);
void cob_accept_float(double *value, const char *picture);

/* MOVE into an alphanumeric item: the source left-justified, padded with
 * spaces or truncated (a numeric source: cob_move_int_alnum and
 * cob_move_float_alnum). */
void cob_move_alnum(char *target, int32_t target_length, const char *source, int32_t source_length);
/* The value an item of `before` integer and `after` fractional digit
 * positions holds (COBOL's MOVE and arithmetic store): the leading digits
 * that do not fit and the fraction past `after` dropped, the magnitude for
 * an unsigned item.  An integer item holds at most COB_INTEGER_DIGITS_MAX
 * digits; cob_fit_float_int stores a double into one. */
int64_t cob_fit_int(int64_t value, int32_t before, int32_t is_signed);
int64_t cob_fit_float_int(double value, int32_t before, int32_t is_signed);
double cob_fit_float(double value, int32_t before, int32_t after, int32_t is_signed);
/* ROUNDED: the value rounded half away from zero to `after` decimals, the
 * binary error corrected as cob_fit_float corrects it. */
double cob_round(double value, int32_t after);
void cob_move_int_alnum(char *target, int32_t target_length, int64_t value, const char *picture);
void cob_move_float_alnum(char *target, int32_t target_length, double value, const char *picture);
/* MOVE of an alphanumeric item into a numeric one: leading blanks, an
 * optional sign, then the digits (and for a float a fraction) that follow. */
int64_t cob_alnum_to_int(const char *source, int32_t length);
double cob_alnum_to_float(const char *source, int32_t length);

/* Alphanumeric comparison, the shorter operand padded with spaces: <0, 0, >0. */
int32_t cob_compare_alnum(const char *left, int32_t left_length, const char *right, int32_t right_length);
/* The ALPHABETIC class tests (enum cob_alphabetic_class): 1 when true. */
int32_t cob_is_alphabetic(const char *data, int32_t length, int32_t which);

/* ACCEPT ... FROM DATE (YYMMDD), DAY (YYDDD), TIME (HHMMSShh) and
 * DAY-OF-WEEK (1 for Monday to 7 for Sunday), in local time where the host
 * provides it and in UTC otherwise. */
int64_t cob_accept_date(void);
int64_t cob_accept_day(void);
int64_t cob_accept_time(void);
int64_t cob_accept_weekday(void);

/* OPEN and CLOSE.  `slot` is the program's handle for the file: OPEN stores
 * the open file there and CLOSE clears it. */
void cob_open(cob_file **slot, const cob_file_desc *desc, int32_t mode);
void cob_close(cob_file **slot);

/* Record I/O.  A WRITE is cob_write_begin, the record's fields written with
 * cob_write_* and cob_write_end; a READ is cob_read_begin, the fields read
 * with cob_read_*, cob_read_end, then cob_at_end for AT END.  The key of a
 * random access, and the key an indexed WRITE inserts, is set first with
 * cob_set_key_*: the record number (from 1) of a relative file, the edited
 * key item of an indexed one.  REWRITE starts with cob_rewrite_begin and
 * replaces the keyed record (random access) or the record last read. */
void cob_set_key_int(cob_file *file, int64_t value, const char *picture);
void cob_set_key_alnum(cob_file *file, const char *data, int32_t length);
void cob_write_begin(cob_file *file);
void cob_rewrite_begin(cob_file *file);
void cob_write_end(cob_file *file);
void cob_read_begin(cob_file *file);
void cob_read_end(cob_file *file);
int32_t cob_at_end(cob_file *file);

#endif
