/* coblib, the cobcy run-time library: the interface the generated code calls.
 *
 * Every entry point uses fixed-width types and pointers only, so its C
 * signature is the same on every target and the compiler declares it with
 * the matching ANVIL function type (src/runtime.c keeps the two in step).
 *
 * Data items live in program storage as COBOL lays them out: bytes whose
 * meaning the item's attributes (cob_attr) give.  The generated code passes
 * an item as a cob_field: its address, its size and its attributes.  Except
 * for COMP-5, COMP-1, COMP-2, INDEX and POINTER items, which hold native
 * machine values, the bytes are the same on every target. */
#ifndef COB_H
#define COB_H

#include <stdint.h>

/* The categories of data (cob_attr.type). */
enum cob_type {
    COB_TYPE_GROUP = 1,
    COB_TYPE_ALPHANUMERIC = 2,
    COB_TYPE_ALPHABETIC = 3,
    COB_TYPE_ALPHANUMERIC_EDITED = 4,
    COB_TYPE_NUMERIC_EDITED = 5,
    /* Zoned decimal: one digit per byte ('0' to '9'); the sign as the
     * attribute flags say.  An overpunched sign keeps a positive digit as it
     * is and adds 0x40 to a negative one ('0' to '9' become 'p' to 'y');
     * reading also accepts the EBCDIC-style letters ('{', 'A' to 'I'
     * positive, '}', 'J' to 'R' negative). */
    COB_TYPE_NUMERIC_DISPLAY = 6,
    /* BINARY, COMP, COMP-4: big-endian two's complement of 2 bytes (1 to 4
     * digits), 4 (5 to 9) or 8 (10 to 18); stores keep the picture's digits. */
    COB_TYPE_NUMERIC_BINARY = 7,
    /* COMP-5: the same sizes in the target's byte order, the full binary
     * range (stores wrap to the size, never to the digits). */
    COB_TYPE_NUMERIC_COMP5 = 8,
    /* PACKED-DECIMAL, COMP-3: two digits per byte, the last byte's low
     * nibble the sign (0xC positive, 0xD negative, 0xF unsigned); an even
     * digit count leaves the first high nibble 0. */
    COB_TYPE_NUMERIC_PACKED = 9,
    /* COMP-1 and COMP-2: IEEE single and double precision, native order. */
    COB_TYPE_NUMERIC_FLOAT = 10,
    COB_TYPE_NUMERIC_DOUBLE = 11,
    /* A cob_decimal (data points to one): intermediate and function results. */
    COB_TYPE_NUMERIC_DECIMAL = 12,
    /* A native pointer (USAGE POINTER). */
    COB_TYPE_POINTER = 13,
    /* A figurative constant or ALL literal: data and size are the pattern,
     * repeated to the other operand's size.  ZERO is the pattern "0" with
     * COB_FLAG_ZERO, which a numeric receiver takes as the value 0. */
    COB_TYPE_ALL = 14
};

/* cob_attr.flags. */
enum cob_flag {
    COB_FLAG_SIGNED = 1,
    COB_FLAG_SIGN_LEADING = 2,
    COB_FLAG_SIGN_SEPARATE = 4,
    COB_FLAG_JUSTIFIED = 8,
    COB_FLAG_BLANK_ZERO = 16,
    /* DECIMAL-POINT IS COMMA: an edited picture's '.' prints ',' and its
     * ',' prints '.'; numeric text read with a ',' point. */
    COB_FLAG_DECIMAL_COMMA = 32,
    COB_FLAG_ZERO = 64
};

/* The static description of an item.  `digits` and `scale` describe numeric
 * items: the digit positions, and the implied decimal places (negative for
 * scaling positions P on the right of the digits: PIC 99PPP has digits 2,
 * scale -3; P on their left adds to the scale: PIC VPP99 digits 2, scale 4).  `picture` is the expanded picture of an
 * edited item in canonical form (lowercase, '.' the decimal point, ',' the
 * comma, '$' the currency symbol, "cr"/"db"; "9(3)" written "999"),
 * NUL-terminated; NULL otherwise.  `currency` is the character the
 * picture's '$' prints ('$' unless CURRENCY SIGN says another). */
typedef struct cob_attr {
    uint8_t type;
    uint8_t digits;
    int8_t scale;
    uint8_t flags;
    uint8_t currency;
    const char *picture;
} cob_attr;

typedef struct cob_field {
    unsigned char *data;
    const cob_attr *attr;
    int32_t size;
} cob_field;

/* The largest digit count of an item and of an exact intermediate value
 * held in an int64_t. */
enum { COB_DIGITS_MAX = 18 };

/* A BINARY or COMP-5 item: its size for its picture's digits (2, 4 or 8 bytes), and the decimal digits of the
 * largest magnitude `size` bytes (1 to COB_BINARY_SIZE_MAX) hold, 2^(8 size) - 1 unsigned, 2^(8 size - 1) signed. */
enum { COB_BINARY_SIZE_MAX = 8 };
static inline int32_t cob_binary_size(int32_t digits)
{
    return digits <= 4 ? 2 : digits <= 9 ? 4 : 8;
}
static inline int32_t cob_binary_digits(int32_t size, int is_signed)
{
    static const int8_t unsigned_digits[COB_BINARY_SIZE_MAX + 1] = { 0, 3, 5, 8, 10, 13, 15, 17, 20 };
    static const int8_t signed_digits[COB_BINARY_SIZE_MAX + 1] = { 0, 3, 5, 7, 10, 12, 15, 17, 19 };
    int32_t bytes = size < 0 ? 0 : size > COB_BINARY_SIZE_MAX ? COB_BINARY_SIZE_MAX : size;
    return is_signed ? signed_digits[bytes] : unsigned_digits[bytes];
}

/* The longest edited picture. */
enum { COB_PICTURE_MAX = 160 };

/* An intermediate result: a 128-bit magnitude (low and high halves), its
 * sign and its scale (decimal places).  `state` is COB_DECIMAL_OK, or why
 * the value is not valid: a division by zero or a result past 128 bits,
 * which a store reports as a size error.  The generated code only
 * allocates these (COB_DECIMAL_SIZE bytes, aligned as a 64-bit integer) and passes pointers. */
typedef struct cob_decimal {
    uint64_t low;
    uint64_t high;
    int32_t scale;
    uint8_t negative;
    uint8_t state;
} cob_decimal;

enum { COB_DECIMAL_SIZE = 24 };
/* The digits a cob_decimal holds whatever they are (10^38 < 2^128). */
enum { COB_DECIMAL_PRECISION = 38 };
enum { COB_DECIMAL_OK = 0, COB_DECIMAL_DIVIDE_BY_ZERO = 1, COB_DECIMAL_OVERFLOW = 2 };

/* Store options: ROUNDED rounds half away from zero to the receiver's
 * scale (otherwise the excess decimals are truncated); SIZE_ERROR reports
 * a result whose integer part does not fit the receiver's digits (or, for
 * COMP-5, its binary size) and leaves the receiver unchanged.  Without
 * SIZE_ERROR the high-order digits are dropped (a COMP-5 item wraps).  A
 * division by zero always leaves the receiver unchanged. */
enum { COB_STORE_ROUNDED = 1, COB_STORE_SIZE_ERROR = 2 };

/* Program control.  cob_finish ends the screen (cob_screen.h), flushes the
 * console and closes every open file. */
void cob_finish(void);
/* STOP RUN: cob_finish, then the end of the run with `status`. */
_Noreturn void cob_stop_run(int32_t status);
/* A fatal run-time error: "\nRuntime error:" message "!\n\n" on standard
 * error, after the open files are flushed; the run ends with status 1. */
_Noreturn void cob_fatal(const char *message);

/* Numeric values.  cob_get_int gives a numeric item's value as an integer
 * at the item's own scale (PIC 9V99 holding 1.25 gives 125; a numeric
 * edited item is de-edited; a float is truncated to the scale); it holds
 * COB_DIGITS_MAX digits.  cob_set_int stores value * 10^-scale into a
 * numeric or numeric-edited item and returns 1 on a size error. */
int64_t cob_get_int(const cob_field *field);
int32_t cob_set_int(cob_field *field, int64_t value, int32_t scale, int32_t options);
double cob_get_double(const cob_field *field);
int32_t cob_set_double(cob_field *field, double value, int32_t options);

/* Intermediate arithmetic on cob_decimal, exact to 38 digits.  A quotient
 * has `scale` decimals (at least its operands' own), truncated.  A power
 * with an integer exponent is exact; another goes through double. */
void cob_decimal_set_field(cob_decimal *d, const cob_field *field);
void cob_decimal_set_int(cob_decimal *d, int64_t value, int32_t scale);
void cob_decimal_add(cob_decimal *d, const cob_decimal *other);
void cob_decimal_subtract(cob_decimal *d, const cob_decimal *other);
void cob_decimal_multiply(cob_decimal *d, const cob_decimal *other);
void cob_decimal_divide(cob_decimal *d, const cob_decimal *other, int32_t scale);
void cob_decimal_power(cob_decimal *d, const cob_decimal *other);
/* Rounds (half away from zero) or truncates d to `scale` decimals. */
void cob_decimal_rescale(cob_decimal *d, int32_t scale, int32_t rounded);
/* -1, 0 or 1; an operand without a value (a division by zero, a result past
 * 38 digits) ends the program with a run-time error. */
int32_t cob_decimal_compare(const cob_decimal *a, const cob_decimal *b);
/* Stores d into a numeric, numeric-edited or alphanumeric item (an
 * alphanumeric one takes the digits of the integer part, as a MOVE of an
 * integer does); returns 1 on a size error or an invalid d. */
int32_t cob_decimal_get_field(const cob_decimal *d, cob_field *field, int32_t options);
double cob_decimal_get_double(const cob_decimal *d);
/* The integer part (truncated) of an expression used as an integer (a
 * subscript, a reference modification, a count); an expression without a
 * value, or an integer part past 64 bits, ends the program with a run-time
 * error, as a relation does. */
int64_t cob_decimal_get_integer(const cob_decimal *d);

/* MOVE, every category pair of the standard (alphanumeric and group moves
 * byte by byte, padded with spaces or truncated on the right, or on the left
 * for JUSTIFIED RIGHT; numeric moves aligned on the decimal point; editing
 * and de-editing; an alphanumeric or group sender read as a number by a
 * numeric receiver: blanks, a sign, digits and a decimal point). */
void cob_move(const cob_field *source, cob_field *target);
/* `count` copies of the `size` bytes at `base` placed after them (the other
 * occurrences of an initialized table element). */
void cob_replicate(unsigned char *base, int32_t size, int32_t count);

/* Comparison by the standard's rules: two numeric operands by value, else
 * as characters (a numeric operand of any usage as the unsigned digits of
 * its digit positions, P scaling positions as zeros; a function result or
 * a floating-point item as its integer digits), the shorter operand padded
 * with spaces (or its ALL pattern repeated).  Returns <0, 0 or >0. */
int32_t cob_compare(const cob_field *left, const cob_field *right);

/* Class tests: 1 when true.  `which` for cob_is_alphabetic is
 * COB_ALPHABETIC, COB_ALPHABETIC_LOWER or COB_ALPHABETIC_UPPER; `set` for
 * cob_is_class is a 256-byte table, nonzero for the class's characters. */
enum { COB_ALPHABETIC = 0, COB_ALPHABETIC_LOWER = 1, COB_ALPHABETIC_UPPER = 2 };
int32_t cob_is_numeric(const cob_field *field);
int32_t cob_is_alphabetic(const cob_field *field, int32_t which);
int32_t cob_is_class(const cob_field *field, const unsigned char *set);

/* The console and DISPLAY.  cob_console(0) is standard output, 1 standard
 * error; a file opened for output (a special name, or DISPLAY UPON a file)
 * is its handle.  DISPLAY writes each operand (cob_display) then the end
 * of the line (cob_display_end, advance 0 for WITH NO ADVANCING).  An item
 * of usage DISPLAY prints its bytes; another numeric item prints as a
 * DISPLAY item of its picture with a trailing overpunched sign would; a
 * pointer prints in hexadecimal. */
typedef struct cob_file cob_file;
cob_file *cob_console(int32_t which);
void cob_display(cob_file *target, const cob_field *field);
void cob_display_end(cob_file *target, int32_t advance);
/* ACCEPT from the console: one input line moved to the item (to a numeric
 * one as numeric text); at the end of input the item is unchanged and the
 * result 1 (ON EXCEPTION), else 0. */
int32_t cob_accept(cob_field *field);
/* ACCEPT ... FROM: the item receives a numeric DISPLAY value (moved by the
 * MOVE rules), in local time where the host has it, else UTC. */
enum {
    COB_ACCEPT_DATE = 0,          /* YYMMDD */
    COB_ACCEPT_DATE_YYYYMMDD = 1,
    COB_ACCEPT_DAY = 2,           /* YYDDD */
    COB_ACCEPT_DAY_YYYYDDD = 3,
    COB_ACCEPT_DAY_OF_WEEK = 4,   /* 1 Monday to 7 Sunday */
    COB_ACCEPT_TIME = 5           /* HHMMSShh */
};
void cob_accept_from(cob_field *field, int32_t what);

/* INSPECT.  cob_inspect_init starts on the inspected item; each
 * BEFORE/AFTER INITIAL phrase narrows the region of the operation that
 * follows it (cob_inspect_before/after, then the operation);
 * cob_inspect_finish ends it.  TALLYING: cob_inspect_tally_target names the counter, then
 * cob_inspect_tally adds the matches of `pattern` (NULL for CHARACTERS)
 * with `mode` ALL, LEADING or CHARACTERS.  REPLACING: cob_inspect_replace
 * (mode ALL, LEADING, FIRST or CHARACTERS) replaces matches of `pattern` by
 * `by`.  Every phrase is matched left to right in one pass, as the standard
 * says: at each position the phrases are tried in order, a match consumes
 * its characters. */
enum { COB_INSPECT_ALL = 0, COB_INSPECT_LEADING = 1, COB_INSPECT_FIRST = 2, COB_INSPECT_CHARACTERS = 3 };
void cob_inspect_init(cob_field *target);
void cob_inspect_before(const cob_field *delimiter);
void cob_inspect_after(const cob_field *delimiter);
void cob_inspect_tally_target(cob_field *counter);
void cob_inspect_tally(int32_t mode, const cob_field *pattern);
void cob_inspect_replace(int32_t mode, const cob_field *pattern, const cob_field *by);
void cob_inspect_converting(const cob_field *from, const cob_field *to);
void cob_inspect_finish(void);

/* STRING: cob_string_init (`pointer` may be NULL), then per sending item
 * its delimiter (cob_string_delimited, NULL for SIZE) and the item
 * (cob_string_append); cob_string_finish returns 1 on overflow. */
void cob_string_init(cob_field *target, cob_field *pointer);
void cob_string_delimited(const cob_field *delimiter);
void cob_string_append(const cob_field *source);
int32_t cob_string_finish(void);

/* UNSTRING: cob_unstring_init (`pointer` may be NULL), the delimiters
 * (cob_unstring_delimiter, `all` 1 for ALL), then each receiver
 * (cob_unstring_into; `delimiter` and `count` may be NULL), then
 * cob_unstring_tallying (may be NULL) and cob_unstring_finish, which
 * returns 1 on overflow. */
void cob_unstring_init(const cob_field *source, cob_field *pointer);
void cob_unstring_delimiter(const cob_field *delimiter, int32_t all);
void cob_unstring_into(cob_field *target, cob_field *delimiter, cob_field *count);
int32_t cob_unstring_finish(cob_field *tallying);

/* CALL by an identifier: the index among `count` program symbols of the
 * name the item holds (blanks around it ignored), made a symbol as the
 * compiler makes a program name one: letters in lower case, digits, '_' for
 * any other character, '_' before a first digit; -1 for none. */
int32_t cob_lookup_program(const cob_field *name, const char *const *names, int32_t count);

/* Intrinsic functions.  Each returns a field the library owns, valid until
 * a later call reuses its slot: the slots form a ring of as many results as
 * cob_function_reserve asked for at most (each program asks, when it
 * starts, for the most function results one of its module's statements
 * holds), so every operand of one statement stays valid.  Numeric results are COB_TYPE_NUMERIC_DECIMAL fields (exact), or
 * COB_TYPE_NUMERIC_DOUBLE for the transcendental ones; alphanumeric results
 * are COB_TYPE_ALPHANUMERIC.  Functions of a list take the arguments as an
 * array of fields.  Date arguments are integers (YYYYMMDD, YYYYDDD, days
 * from 1600-12-31). */
/* CURRENT-DATE's and WHEN-COMPILED's length: YYYYMMDDHHMMSShh and the offset from UTC (+hhmm). */
enum { COB_DATE_TIME_SIZE = 21 };
enum cob_function {
    COB_FN_ABS, COB_FN_ACOS, COB_FN_ANNUITY, COB_FN_ASIN, COB_FN_ATAN, COB_FN_CHAR, COB_FN_COS,
    COB_FN_CURRENT_DATE, COB_FN_DATE_OF_INTEGER, COB_FN_DATE_TO_YYYYMMDD, COB_FN_DAY_OF_INTEGER,
    COB_FN_DAY_TO_YYYYDDD, COB_FN_E, COB_FN_EXP, COB_FN_EXP10, COB_FN_FACTORIAL, COB_FN_FRACTION_PART,
    COB_FN_INTEGER, COB_FN_INTEGER_OF_DATE, COB_FN_INTEGER_OF_DAY, COB_FN_INTEGER_PART, COB_FN_LENGTH,
    COB_FN_LOG, COB_FN_LOG10, COB_FN_LOWER_CASE, COB_FN_MAX, COB_FN_MEAN, COB_FN_MEDIAN, COB_FN_MIDRANGE,
    COB_FN_MIN, COB_FN_MOD, COB_FN_NUMVAL, COB_FN_NUMVAL_C, COB_FN_ORD, COB_FN_ORD_MAX, COB_FN_ORD_MIN,
    COB_FN_PI, COB_FN_PRESENT_VALUE, COB_FN_RANDOM, COB_FN_RANGE, COB_FN_REM, COB_FN_REVERSE, COB_FN_SIGN,
    COB_FN_SIN, COB_FN_SQRT, COB_FN_STANDARD_DEVIATION, COB_FN_SUM, COB_FN_TAN, COB_FN_TRIM,
    COB_FN_TRIM_LEADING, COB_FN_TRIM_TRAILING, COB_FN_UPPER_CASE, COB_FN_VARIANCE, COB_FN_WHEN_COMPILED
};
/* FUNCTION f(arguments): `count` arguments (MAX, MIN, ... any number; the
 * others as the standard says).  WHEN-COMPILED takes the compilation time
 * as one alphanumeric argument (the 21 characters of CURRENT-DATE). */
cob_field *cob_function(int32_t function, int32_t count, cob_field **arguments);
/* Grows the ring of function results to `count` slots (it never shrinks; a slot keeps its place). */
void cob_function_reserve(int32_t count);

/* The FILE STATUS codes (ISO 1989:1985, 9.1.12 I-O status) the file
 * operations return as numbers: a status below COB_STATUS_AT_END is a
 * success; the class (status / 10) 1 is AT END, 2 INVALID KEY. */
enum cob_file_status {
    COB_STATUS_OK = 0,
    COB_STATUS_DUPLICATE = 2,
    COB_STATUS_LENGTH = 4,
    COB_STATUS_OPTIONAL_ABSENT = 5,
    COB_STATUS_NO_REEL = 7,
    COB_STATUS_AT_END = 10,
    COB_STATUS_RELATIVE_TOO_LARGE = 14,
    COB_STATUS_SEQUENCE = 21,
    COB_STATUS_DUPLICATE_KEY = 22,
    COB_STATUS_NOT_FOUND = 23,
    COB_STATUS_BOUNDARY = 24,
    COB_STATUS_PERMANENT = 30,
    COB_STATUS_FULL = 34,
    COB_STATUS_ABSENT = 35,
    COB_STATUS_MODE_DENIED = 37,
    COB_STATUS_LOCKED = 38,
    COB_STATUS_ATTRIBUTES = 39,
    COB_STATUS_ALREADY_OPEN = 41,
    COB_STATUS_NOT_OPEN = 42,
    COB_STATUS_NO_READ = 43,
    COB_STATUS_RECORD_SIZE = 44,
    COB_STATUS_NO_NEXT = 46,
    COB_STATUS_NOT_INPUT = 47,
    COB_STATUS_NOT_OUTPUT = 48,
    COB_STATUS_NOT_I_O = 49,
    /* ISO 2002's file-sharing conflict: OPEN of a table another OPEN of the run holds. */
    COB_STATUS_SHARING = 61,
    /* Implementor-defined: a table whose numeric fields hold numbers only (written by xBase) cannot hold a record
     * whose numeric item holds other bytes. */
    COB_STATUS_NOT_HELD = 90
};
/* A status's class is status / COB_STATUS_CLASS. */
enum { COB_STATUS_CLASS = 10, COB_STATUS_CLASS_AT_END = 1, COB_STATUS_CLASS_INVALID_KEY = 2 };

/* Files.  The compiler emits one constant cob_file_desc per file and a
 * cob_file * slot (NULL while the file is closed).  Every operation sets
 * the FILE STATUS item (if any) to the two-character status of the
 * standard and returns the status as a number (0, 2, 4, 10, 21, 22, 23,
 * 30, 34, 35, 37, 41, 42, 43, 44, 46, 47, 48, 49, ...).  `handled` says
 * what the statement handles: COB_HANDLES_AT_END (AT END, for 1x),
 * COB_HANDLES_INVALID_KEY (INVALID KEY, for 2x), COB_HANDLES_ERROR (a USE
 * declarative for the file: any unsuccessful status), COB_HANDLES_IN_MODE
 * shifted left by an open mode (a USE declarative for the files open in that
 * mode: any unsuccessful status while the file is open so).  An unsuccessful
 * status that is not handled and has no FILE STATUS item is fatal. */
enum cob_organization {
    COB_ORG_SEQUENTIAL = 0,
    COB_ORG_LINE_SEQUENTIAL = 1,
    COB_ORG_RELATIVE = 2,
    COB_ORG_INDEXED = 3,
    COB_ORG_SORT = 4
};

enum cob_access { COB_ACCESS_SEQUENTIAL = 0, COB_ACCESS_RANDOM = 1, COB_ACCESS_DYNAMIC = 2 };
enum cob_open_mode { COB_OPEN_INPUT = 0, COB_OPEN_OUTPUT = 1, COB_OPEN_EXTEND = 2, COB_OPEN_IO = 3 };
enum { COB_HANDLES_AT_END = 1, COB_HANDLES_INVALID_KEY = 2, COB_HANDLES_ERROR = 4, COB_HANDLES_IN_MODE = 8 };

/* cob_file_desc.flags. */
enum {
    COB_FILE_OPTIONAL = 1,
    /* WRITE ... ADVANCING is used: records are lines placed by the
     * ADVANCING phrase (a print file). */
    COB_FILE_PRINT = 2,
    /* A variable-length sequential file: each record preceded by its
     * length as 4 big-endian bytes. */
    COB_FILE_VARIABLE = 4
};

struct cob_rdd_desc;

/* `assign` is the name of the external file (ASSIGN TO literal or device
 * name, or VALUE OF FILE-ID), unless `assign_field` names an item holding
 * it (trailing blanks removed).  `record` is the record area (its size the
 * longest record); `record_depending`, when set, receives the length of a
 * record read and gives the length of one written (RECORD VARYING ...
 * DEPENDING ON).  `relative_key` is the RELATIVE KEY item.  A relative or
 * indexed file has `rdd`, its description as a table (cob_rdd.h), whose
 * name, organization, access and OPTIONAL OPEN takes from this
 * description.
 * print_command runs as "command name" after a file is closed (the PRINTER spool), and the
 * file is removed when the command succeeds. */
typedef struct cob_file_desc {
    const char *select_name;
    const char *assign;
    cob_field *assign_field;
    cob_field *record;
    cob_field *status;
    cob_field *record_depending;
    cob_field *relative_key;
    const struct cob_rdd_desc *rdd;
    const char *print_command;
    int32_t organization;
    int32_t access;
    int32_t record_min;
    int32_t flags;
} cob_file_desc;

/* OPEN and CLOSE (`options`: COB_CLOSE_*).  CLOSE REEL or UNIT of a file
 * on another medium (all files here) leaves it open with status 07; WITH
 * NO REWIND (CLOSE, or OPEN with COB_OPEN_NO_REWIND added to the mode)
 * does its work with status 07; WITH LOCK closes it for the rest of the run
 * (an OPEN gets status 38). */
enum { COB_OPEN_NO_REWIND = 8 };
int32_t cob_open(cob_file **slot, const cob_file_desc *desc, int32_t mode, int32_t handled);
enum { COB_CLOSE_NORMAL = 0, COB_CLOSE_LOCK = 1, COB_CLOSE_NO_REWIND = 2, COB_CLOSE_REEL = 3 };
int32_t cob_close(cob_file **slot, const cob_file_desc *desc, int32_t options, int32_t handled);
/* The mode a file is open in (enum cob_open_mode), -1 when it is closed
 * (USE ... ON INPUT, OUTPUT, I-O, EXTEND procedures follow it). */
int32_t cob_file_open_mode(cob_file **slot);

/* READ: COB_READ_NEXT (sequential access, or READ NEXT), COB_READ_PREVIOUS,
 * COB_READ_KEY (random: by the RELATIVE KEY, or by key number `key` of an
 * indexed file).  The record goes to the record area. */
enum { COB_READ_NEXT = 0, COB_READ_PREVIOUS = 1, COB_READ_KEY = 2 };
int32_t cob_read(cob_file **slot, const cob_file_desc *desc, int32_t how, int32_t key, int32_t handled);

/* WRITE of `size` bytes from the record area (the record's own length).
 * `advancing`: COB_ADVANCE_NONE, or BEFORE/AFTER `lines` lines (or PAGE). */
enum { COB_ADVANCE_NONE = 0, COB_ADVANCE_BEFORE = 1, COB_ADVANCE_AFTER = 2, COB_ADVANCE_BEFORE_PAGE = 3, COB_ADVANCE_AFTER_PAGE = 4 };
int32_t cob_write(cob_file **slot, const cob_file_desc *desc, int32_t size, int32_t advancing, int32_t lines, int32_t handled);
int32_t cob_rewrite(cob_file **slot, const cob_file_desc *desc, int32_t size, int32_t handled);
int32_t cob_delete(cob_file **slot, const cob_file_desc *desc, int32_t handled);
/* START: position at the first record whose key `key` (or the RELATIVE KEY)
 * satisfies `relation` against the key's value in the record area (the
 * first `length` bytes of the key; 0 for all of it). */
enum { COB_START_EQUAL = 0, COB_START_GREATER = 1, COB_START_NOT_LESS = 2, COB_START_LESS = 3, COB_START_NOT_GREATER = 4 };
int32_t cob_start(cob_file **slot, const cob_file_desc *desc, int32_t relation, int32_t key, int32_t length, int32_t handled);

/* SORT and MERGE.  A sort file (an SD) is a cob_file_desc of organization
 * COB_ORG_SORT; its slot holds the sort while it runs.  cob_sort_init takes
 * the keys (fields of the SD's record area, `descending` 1 for each
 * descending key) and the collating order of the alphanumeric keys
 * (native).  Records come from cob_sort_using (an input file, opened and
 * closed by the library) or cob_sort_release (RELEASE, the record area);
 * cob_sort_return (RETURN) gives them back in order (10 at the end), or
 * cob_sort_giving writes every record to each of `count` output files (the
 * GIVING files, each opened and closed by the library).  MERGE is cob_sort_init
 * with every input given by cob_sort_using: the inputs must be in order.
 * Records with equal keys keep the order they came in.  Large sorts spill
 * to temporary files. */
int32_t cob_sort_init(cob_file **slot, const cob_file_desc *desc, int32_t key_count, cob_field **keys, const int32_t *descending);
int32_t cob_sort_using(cob_file **slot, cob_file **file, const cob_file_desc *file_desc);
int32_t cob_sort_release(cob_file **slot);
int32_t cob_sort_return(cob_file **slot, int32_t handled);
int32_t cob_sort_giving(cob_file **slot, int32_t count, cob_file **const *files, const cob_file_desc *const *descs);
void cob_sort_close(cob_file **slot);

#endif
