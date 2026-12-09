/* Relative and indexed files: the interface the code cobcy generates calls (docs/FILES.md).
 *
 * A file is a dBASE III table (the DBF file Clipper and xbase read) holding one table record per COBOL record, and, for
 * an indexed file, one Clipper NTX index per record key.  The compiler emits a cob_rdd_desc per file, a constant, and
 * calls the operations below with the record area, COBOL byte storage laid out by USAGE.  Each operation returns the
 * two-digit FILE STATUS as a number (COB_STATUS_*: 0 for "00", 23 for "23"); AT END is a status from 10 to 19 and
 * INVALID KEY one from 20 to 29.  Every type has a fixed width, so the signatures are the same on every target. */
#ifndef COB_RDD_H
#define COB_RDD_H

#include "cob.h"

#include <stdint.h>

typedef struct cob_rdd_file cob_rdd_file;

/* START's relation between the records' key and the key given: cob.h's COB_START_*, and the first or last record. */
enum cob_rdd_relation {
    COB_RDD_EQUAL = COB_START_EQUAL,
    COB_RDD_GREATER = COB_START_GREATER,
    COB_RDD_NOT_LESS = COB_START_NOT_LESS,
    COB_RDD_LESS = COB_START_LESS,
    COB_RDD_NOT_GREATER = COB_START_NOT_GREATER,
    COB_RDD_FIRST = COB_START_NOT_GREATER + 1,
    COB_RDD_LAST = COB_START_NOT_GREATER + 2
};

/* READ NEXT and READ PREVIOUS: cob.h's COB_READ_*. */
enum cob_rdd_direction {
    COB_RDD_NEXT = COB_READ_NEXT,
    COB_RDD_PREVIOUS = COB_READ_PREVIOUS
};

/* An item of the record: its data name (a field's becomes the table's field name), its place in the record and its
 * attributes (cob.h), which say how it is stored.  A DISPLAY, BINARY, COMP-5 or PACKED-DECIMAL item is numeric, its
 * scale the decimals among its digits (0 to its digits; the digits follow from the storage); any other item is
 * alphanumeric, held as its bytes. */
typedef struct cob_rdd_item {
    const char *name;
    int32_t offset;
    int32_t length;
    const cob_attr *attr;
} cob_rdd_item;

/* A record key: the item, and whether it takes duplicates.  Its index is the file named as the table, then ".ntx" for
 * the RECORD KEY and ".ntx<n>" for the n-th ALTERNATE RECORD KEY. */
typedef struct cob_rdd_key {
    cob_rdd_item item;
    int32_t duplicates;
} cob_rdd_key;

/* The static description of a relative or indexed file.  `fields` are the elementary items of the record (of its
 * longest record description), in offset order, side by side from offset 0 to record_max: each a field of the table.
 * `keys` (indexed files) holds the RECORD KEY first, then the ALTERNATE RECORD KEYs.  relative_digits is the number
 * of digits of the RELATIVE KEY item (0: none, or no limit). */
typedef struct cob_rdd_desc {
    const char *name;
    int32_t organization;
    int32_t access;
    int32_t optional;
    int32_t record_min;
    int32_t record_max;
    int32_t field_count;
    const cob_rdd_item *fields;
    int32_t key_count;
    const cob_rdd_key *keys;
    int32_t relative_digits;
} cob_rdd_desc;

/* OPEN (mode: enum cob_open_mode) stores the open file in *slot, CLOSE clears it.  OUTPUT makes the table and its
 * indexes anew; INPUT, I-O and EXTEND open them (an index that is missing is made from the table). */
int32_t cob_rdd_open(cob_rdd_file **slot, const cob_rdd_desc *desc, int32_t mode);
int32_t cob_rdd_close(cob_rdd_file **slot);

/* READ NEXT or PREVIOUS (enum cob_rdd_direction) in the order of the key of reference (a relative file: the record
 * numbers); `relative` (NULL: none) gets the record's number in a relative file. */
int32_t cob_rdd_read(cob_rdd_file *file, unsigned char *record, int32_t direction, int64_t *relative);
/* A random READ: of the record whose key `key` (0: the RECORD KEY, n: the n-th ALTERNATE) equals that key's item in
 * `record`, which becomes the key of reference; of a relative file, record number `relative`. */
int32_t cob_rdd_read_key(cob_rdd_file *file, unsigned char *record, int32_t key, int64_t relative);
/* START: the first record whose key `key` relates so (enum cob_rdd_relation) to the key's item in `record`, or the
 * last one for LESS and NOT_GREATER; `length` (0: the whole key) compares the first bytes of an alphanumeric key only.
 * A relative file compares record numbers with `relative`. */
int32_t cob_rdd_start(cob_rdd_file *file, const unsigned char *record, int32_t key, int32_t relation, int32_t length,
                      int64_t relative);
/* WRITE of `length` bytes of the record area (record_min to record_max; the rest of the record is spaces).  A relative
 * file's record number is *relative with random or dynamic access, and is stored there with sequential access. */
int32_t cob_rdd_write(cob_rdd_file *file, const unsigned char *record, int32_t length, int64_t *relative);
/* REWRITE of the record last read (sequential access) or of the record with the RECORD KEY (relative: the number) of
 * the record area. */
int32_t cob_rdd_rewrite(cob_rdd_file *file, const unsigned char *record, int32_t length, int64_t relative);
int32_t cob_rdd_delete(cob_rdd_file *file, const unsigned char *record, int64_t relative);
/* The length of the record the last READ returned: record_max, or for records of varying length (record_min below
 * record_max) the length it was written with. */
int32_t cob_rdd_record_length(const cob_rdd_file *file);
/* Closes every file still open (STOP RUN and the end of the program). */
void cob_rdd_finish(void);

#endif
