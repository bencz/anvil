/* Declarations shared by the sources of relative and indexed files (rdd_dbf.c, rdd_ntx.c, rdd_file.c) and their unit
 * test: dBASE III tables and Clipper's NTX indexes, ported from the xbase runtime's RDD, and the conversions between a
 * COBOL record and a table record.  The interface the compiler calls is cob_rdd.h. */
#ifndef COB_RDD_INTERNAL_H
#define COB_RDD_INTERNAL_H

#include "cob_internal.h"
#include "cob_rdd.h"

/* The table's header, field descriptor and field name sizes are cob_internal.h's COB_DBF_*. */
enum {
    COB_RDD_DELETED = '*',
    COB_RDD_LIVE = ' ',
    COB_RDD_NTX_PAGE = 1024,
    COB_RDD_KEY_MAX = 256,
    /* An entry's head before its key: the child page's offset and the record number (4 bytes each). */
    COB_RDD_NTX_ENTRY_HEAD = 8,
    /* Levels a tree may have: more than 4 GB of pages hold. */
    COB_RDD_NTX_DEPTH = 40,
    /* Pages an open index keeps in memory; an operation pins at most six. */
    COB_RDD_NTX_CACHE = 32,
    /* Pages an operation's log keeps to undo it: an insertion or a removal reads at most four a level (the path's page,
     * its two siblings, a free page), a REWRITE's removal and insertion eight, so an operation on a tree of up to 15
     * levels (keys of 256 bytes: some 30,000; of 20 bytes: past 10^15) is always undone; one on a deeper tree that
     * fails may not be (status 30, the index as the failure left it). */
    COB_RDD_NTX_UNDO = 128,
    /* The work area of splits, shifts and joins: 2 * max + 4 entries, below 2 * 1022 + 4 * entry size bytes. */
    COB_RDD_NTX_SCRATCH = 2 * COB_RDD_NTX_PAGE + 4 * (COB_RDD_KEY_MAX + COB_RDD_NTX_ENTRY_HEAD),
    /* Digits a number of a record holds: those of an intermediate value of numeric.c (38). */
    COB_RDD_DIGITS_MAX = 38
};

/* How an item is held in a table: an alphanumeric item as its bytes, a DISPLAY number as a numeric field, a binary
 * (BINARY or COMP-5) or packed item as its bytes. */
enum cob_rdd_kind {
    COB_RDD_ALPHANUMERIC = 0,
    COB_RDD_DISPLAY = 1,
    COB_RDD_BINARY = 2,
    COB_RDD_PACKED = 3
};

/* Keys compare as bytes (unsigned). */
static inline int cob_rdd_compare(const unsigned char *a, const unsigned char *b, uint32_t length)
{
    return cob_memcmp(a, b, length);
}

/* `size` bytes at `offset` of an open file, all of them or false. */
bool cob_rdd_read_at(int fd, int64_t offset, void *data, size_t size);
bool cob_rdd_write_at(int fd, int64_t offset, const void *data, size_t size);

/* Results of opening a table or an index. */
enum {
    COB_RDD_OPENED = 0,
    COB_RDD_ABSENT = 1,
    COB_RDD_DENIED = 2,
    COB_RDD_INVALID = 3
};

/* A table's field: its name (at most 10 characters, NUL-terminated), type (C N F D L M), length and decimals, and
 * its offset in the record (the deletion flag at 0). */
typedef struct cob_rdd_dbf_field {
    char name[COB_DBF_FIELD_NAME];
    char type;
    uint32_t length;
    uint32_t decimals;
    uint32_t offset;
} cob_rdd_dbf_field;

typedef struct cob_rdd_dbf {
    int fd;
    bool writable;
    /* The table changed since it was opened: its header gets today's date when it is closed. */
    bool changed;
    uint32_t records;
    uint32_t header_length;
    uint32_t record_length;
    uint32_t field_count;
    /* cob_rdd_dbf_read_field's place: the next field's index and offset, and the last field read (index
     * next_field - 1), so that fields read in order, the last one again included, cost one read each. */
    uint32_t next_field;
    uint32_t next_offset;
    cob_rdd_dbf_field last;
} cob_rdd_dbf;

/* Whether a table holds `count` fields and records of `record_length` bytes (deletion flag included): its header's
 * 16-bit lengths, of the header (32 bytes per field and 34, so at most 2,046 fields) and of a record, hold them. */
bool cob_rdd_dbf_size_fits(uint32_t count, uint64_t record_length);
/* The 32-byte header of a new table of `count` fields, dated year/month/day: its header length (the header, 32 bytes
 * per field and 2), or 0 when a field cannot be stored; the record length (deletion flag included) in *record_length. */
uint32_t cob_rdd_dbf_encode_header(unsigned char *out, const cob_rdd_dbf_field *fields, uint32_t count, int year,
                                   int month, int day, uint32_t *record_length);
/* A field's 32-byte descriptor. */
void cob_rdd_dbf_encode_field(unsigned char *out, const cob_rdd_dbf_field *field);
/* Whether a table can hold a field of that type, length and decimals (as Clipper makes them). */
bool cob_rdd_dbf_field_fits(char type, uint32_t length, uint32_t decimals);
/* Creates (or empties) the table, open for reading and writing. */
bool cob_rdd_dbf_create(cob_rdd_dbf *dbf, const char *name, const cob_rdd_dbf_field *fields, uint32_t count);
/* COB_RDD_OPENED, or why not. */
int cob_rdd_dbf_open(cob_rdd_dbf *dbf, const char *name, bool writable);
/* Field `index` (from 0) of an open table, read from its header. */
bool cob_rdd_dbf_read_field(cob_rdd_dbf *dbf, uint32_t index, cob_rdd_dbf_field *field);
/* Record `number` (from 1), record_length bytes, the deletion flag first. */
bool cob_rdd_dbf_read(cob_rdd_dbf *dbf, uint32_t number, unsigned char *record);
bool cob_rdd_dbf_write(cob_rdd_dbf *dbf, uint32_t number, const unsigned char *record);
/* A record after the last one, with the end mark after it; the header's count updated. */
bool cob_rdd_dbf_append(cob_rdd_dbf *dbf, const unsigned char *record);
/* The table back to its first `records` records (the end mark after them, the header's count); the file keeps its
 * length, its bytes past the end mark are no records. */
bool cob_rdd_dbf_truncate(cob_rdd_dbf *dbf, uint32_t records);
/* `count` copies of the record after the last one (the empty slots before a relative record far past the end). */
bool cob_rdd_dbf_append_copies(cob_rdd_dbf *dbf, const unsigned char *record, uint32_t count);
bool cob_rdd_dbf_set_deleted(cob_rdd_dbf *dbf, uint32_t number, bool deleted);
/* Writes the header's date and count when the table changed. */
bool cob_rdd_dbf_flush(cob_rdd_dbf *dbf);
bool cob_rdd_dbf_close(cob_rdd_dbf *dbf);

/* What an index orders: its key expression's text (at most 256 characters), the key's length and decimals, and its
 * flags. */
typedef struct cob_rdd_ntx_info {
    const char *expression;
    uint32_t key_length;
    uint32_t key_decimals;
    bool unique;
    bool descending;
} cob_rdd_ntx_info;

typedef struct cob_rdd_ntx_page {
    uint32_t offset;
    uint32_t pins;
    uint32_t used;
    bool dirty;
    unsigned char bytes[COB_RDD_NTX_PAGE];
} cob_rdd_ntx_page;

typedef struct cob_rdd_ntx_undo {
    uint32_t offset;
    unsigned char bytes[COB_RDD_NTX_PAGE];
} cob_rdd_ntx_undo;

typedef struct cob_rdd_ntx_step {
    uint32_t page;
    uint32_t pos;
} cob_rdd_ntx_step;

typedef struct cob_rdd_ntx {
    int fd;
    bool writable;
    char expression[COB_RDD_KEY_MAX + 1];
    uint32_t key_length;
    uint32_t key_decimals;
    bool unique;
    bool descending;
    /* The index has a FOR condition, which coblib does not evaluate. */
    bool condition;
    uint32_t entry_size;
    uint32_t max;
    uint32_t half;
    /* Where the entries start in a page. */
    uint32_t base;
    uint32_t signature;
    uint32_t root;
    uint32_t free_list;
    /* The offset a page added at the end of the file gets. */
    uint32_t end;
    uint32_t version;
    uint64_t generation;
    bool header_dirty;
    bool changed;
    /* The cursor: path[0] is the root; the last level holds the page and index of the entry, the others the page and
     * the index of the child descended. */
    cob_rdd_ntx_step path[COB_RDD_NTX_DEPTH];
    uint32_t depth;
    bool on;
    uint32_t on_record;
    /* Changes made, and their number when the cursor was placed. */
    uint32_t changes;
    uint32_t placed;
    uint32_t clock;
    unsigned char scratch[COB_RDD_NTX_SCRATCH];
    cob_rdd_ntx_page cache[COB_RDD_NTX_CACHE];
    /* An operation begun (cob_rdd_ntx_begin): every page it read as it was, and the header's fields, to undo it;
     * `undoable` false once it read more pages than the log holds. */
    bool logging;
    bool undoable;
    uint32_t undo_count;
    uint32_t saved_root;
    uint32_t saved_free_list;
    uint32_t saved_end;
    uint32_t saved_version;
    uint64_t saved_generation;
    cob_rdd_ntx_undo undo[COB_RDD_NTX_UNDO];
} cob_rdd_ntx;

/* An operation on an index (the insertions and removals of one WRITE, REWRITE or DELETE): cob_rdd_ntx_begin starts
 * it, cob_rdd_ntx_end keeps its changes (after cob_rdd_ntx_flush wrote them), cob_rdd_ntx_rollback undoes them,
 * written or not: the pages it read written back as they were, the pages it added past the end dropped, the header as
 * it was.  False when it cannot be undone (an I/O error, or more pages read than COB_RDD_NTX_UNDO). */
void cob_rdd_ntx_begin(cob_rdd_ntx *x);
void cob_rdd_ntx_end(cob_rdd_ntx *x);
bool cob_rdd_ntx_rollback(cob_rdd_ntx *x);
/* Tests: the `count`-th cob_rdd_write_at from now fails, once (0: none); an index made anew finds no memory to sort
 * its keys (`deny`), so that it is made by adding them one by one. */
void cob_rdd_test_fail_write(uint32_t count);
void cob_rdd_test_deny_sort_memory(bool deny);

/* The bytes of work memory a build of `entries` keys of `key_length` bytes uses. */
size_t cob_rdd_ntx_build_memory(uint32_t key_length, uint32_t entries);
/* Writes a new index of `count` entries (keys[order[i]], records[order[i]] in key order; order NULL: as given), laid
 * out as Clipper's and xbase's INDEX ON lay them out.  `work` holds cob_rdd_ntx_build_memory bytes (NULL: allocated
 * and freed here). */
bool cob_rdd_ntx_build(const char *name, const cob_rdd_ntx_info *info, const unsigned char *keys, const uint32_t *records,
                       const uint32_t *order, uint32_t count, void *work);
int cob_rdd_ntx_open(cob_rdd_ntx *ntx, const char *name, bool writable);
/* Writes the pages and the header that changed. */
bool cob_rdd_ntx_flush(cob_rdd_ntx *ntx);
bool cob_rdd_ntx_close(cob_rdd_ntx *ntx);
/* The cursor.  Each returns 1 on an entry (its record number in *record), 0 when there is none there, -1 after an
 * error of the file. */
int cob_rdd_ntx_first(cob_rdd_ntx *ntx, uint32_t *record);
int cob_rdd_ntx_last(cob_rdd_ntx *ntx, uint32_t *record);
int cob_rdd_ntx_next(cob_rdd_ntx *ntx, uint32_t *record);
int cob_rdd_ntx_prev(cob_rdd_ntx *ntx, uint32_t *record);
/* The first entry whose key's first `length` bytes come after `key` (`past`) or not before it; `backward`: the last
 * entry before that one. */
int cob_rdd_ntx_seek(cob_rdd_ntx *ntx, const unsigned char *key, uint32_t length, bool past, bool backward, uint32_t *record);
/* The entry (key, record): 1 when there, 0 when not. */
int cob_rdd_ntx_find(cob_rdd_ntx *ntx, const unsigned char *key, uint32_t record);
/* The key of the entry the cursor is on (key_length bytes), copied to `key`. */
bool cob_rdd_ntx_key(cob_rdd_ntx *ntx, unsigned char *key);
/* Whether the cursor is on record `record`'s entry with nothing changed since it got there. */
bool cob_rdd_ntx_at(const cob_rdd_ntx *ntx, uint32_t record);
/* Adds the entry after those of an equal key (a unique index keeps the first: adding an equal key is nothing), and
 * removes one (nothing when it is not there).  The cursor is then on none. */
bool cob_rdd_ntx_insert(cob_rdd_ntx *ntx, const unsigned char *key, uint32_t record);
bool cob_rdd_ntx_delete(cob_rdd_ntx *ntx, const unsigned char *key, uint32_t record);
/* Walks the whole tree checking its structure: key order, an entry or more in every page but an empty root leaf, every
 * leaf at one depth, the free list.  The entry count in *entries. */
bool cob_rdd_ntx_check(cob_rdd_ntx *ntx, uint64_t *entries);

/* A number of a record: its digits ('0' to '9', the last `scale` after the decimal point) and its sign. */
typedef struct cob_rdd_number {
    bool negative;
    uint32_t count;
    uint32_t scale;
    char digits[COB_RDD_DIGITS_MAX];
} cob_rdd_number;

/* The `length` bytes of an item held as its bytes, from the record area to the table's field or back: a COMP-5 item's
 * in little-endian order (a DBF's own order, the same on every host), any other's as they are. */
void cob_rdd_item_bytes(const cob_rdd_item *item, const unsigned char *from, unsigned char *to, uint32_t length);
/* The item's kind (enum cob_rdd_kind) and the decimals of a numeric item (0 for another). */
int cob_rdd_item_kind(const cob_rdd_item *item);
int32_t cob_rdd_item_scale(const cob_rdd_item *item);
/* Whether the files can hold the item: a scale from 0 to its digits, at most 38 digits (a DISPLAY item), 19 bytes
 * (packed) or 8 bytes (binary), at most 65535 bytes. */
bool cob_rdd_item_valid(const cob_rdd_item *item);
/* The item's number, read by numeric.c (its digits padded with zeros to those of its storage); false when a DISPLAY
 * item is all blanks (as a blank numeric field of a table is). */
bool cob_rdd_item_get(const cob_rdd_item *item, const unsigned char *data, cob_rdd_number *number);
/* Stores the number into the item as a MOVE does (numeric.c): leading digits it has no room for dropped, the fraction
 * past its scale truncated, the sign dropped for an unsigned item. */
void cob_rdd_item_put(const cob_rdd_item *item, unsigned char *data, const cob_rdd_number *number);
/* Str()'s width of a numeric item's numbers: the integer digits (at least one) with a column for the sign of a signed
 * item, then the point and the decimals.  The numeric fields of the tables coblib makes, and their numeric keys, have
 * one column more, first (rdd_file.c); a table xBase wrote has this width. */
uint32_t cob_rdd_number_width(const cob_rdd_item *item);
/* A number as Clipper's Str( n, width, decimals ) writes it into a numeric field (right-aligned, '-' before the first
 * digit); stars when it does not fit. */
void cob_rdd_number_text(const cob_rdd_number *number, uint32_t width, uint32_t decimals, char *out);
/* A numeric field's text read as a number of `decimals` decimals; false when it is blank. */
bool cob_rdd_number_parse(const char *text, uint32_t width, uint32_t decimals, cob_rdd_number *number);
/* A numeric field's text turned into Clipper's NTX key of it, in place: blanks and the sign as '0', and for a negative
 * number each digit d as 0x5C - d, so that bytes compare as the numbers do. */
void cob_rdd_numeric_key(unsigned char *text, uint32_t width);

#endif
