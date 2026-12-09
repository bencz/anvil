# Relative and indexed files: dBASE III tables and NTX indexes

coblib keeps a relative or indexed file as a dBASE III table (a DBF file) and, for an indexed file, one Clipper NTX
index per record key, in the formats Clipper 5 and xbase write: their programs read and change the files a COBOL
program writes, and the other way round. The formats and the B-tree algorithms are ported from the xbase runtime's
RDD (`runtime/src/rdd/dbf.c`, `ntx.c`), without its locks, caches of shared files or value types; coblib is
single-threaded and opens a file once.

| File | Contents |
|------|----------|
| `coblib/cob_rdd.h` | the interface the compiler calls: the file description and the operations |
| `coblib/rdd_internal.h` | the table, index and number layers, shared with the unit test |
| `coblib/rdd_dbf.c` | dBASE III tables |
| `coblib/rdd_ntx.c` | NTX indexes: the B-tree, its cursor, the bulk build, a structure check |
| `coblib/rdd_record.c` | the numbers of zoned, binary and packed items (read and written by `numeric.c`), as table fields and as index keys |
| `coblib/rdd_file.c` | OPEN, CLOSE, READ, START, WRITE, REWRITE, DELETE and their FILE STATUS |
| `tests/unit/rdd_test.c` | the unit checks (`make test-unit`; under qemu by `make test-cross`) |

`file.c` calls this interface for every relative and indexed file (RUNTIME.md, "Files"); the compiler emits the
description (MAPPING.md, "Files").

## Tables

Every binary number is little-endian, written byte by byte, so every host writes the same bytes.

* The header, 32 bytes: the version `0x03` (a table with memo fields, `0x83`, opens, but its fields match no COBOL
  record), the date of the last update as Clipper writes it (the year's last two digits, the month, the day), the
  record count (32 bits), the header's length and the record's length (16 bits each), zeros.
* A 32-byte descriptor per field: the name (at most 10 characters, NUL-padded), the type, the length at byte 16 and
  the decimals at 17 (a character field longer than 255 bytes keeps the high byte of its length in byte 17, as
  Clipper does), zeros. Then `0x0D` and `0x00`; the header's length counts both (a table that ends its descriptors
  with `0x0D` alone, as dBASE does, opens too).
* The records: a deletion flag (`' '`, or `'*'` for a deleted record) and the fields' text, back to back, then `0x1A`
  after the last record. An append writes the record with the end mark after it, then the header's date and count;
  CLOSE writes the date and count of a table that changed.

A record of the COBOL file is a record of the table, each elementary item of the record description (`fields` of the
description, side by side from offset 0) a field:

* An alphanumeric item (or a group passed as one item) is a `C` field of its length holding its bytes.
* A DISPLAY numeric item is an `N` field of its decimals, its width a first column, the integer digits (at least
  one), a column for the sign of a signed item, and the point and the decimals when it has decimals. It holds the
  number as Clipper's `Str( n, width, decimals )` writes it: right-aligned, `-` before the first digit, `0` before
  the point of a fraction; an item of blanks is a field of blanks. A record area holds any bytes, so an item whose
  bytes are no number that reads back as the same bytes (letters, blanks among digits, a negative zero, an EBCDIC
  overpunch) is held as `~` in the first column and its bytes after it: every record reads back as it was written.
* A BINARY or PACKED-DECIMAL item is a `C` field of its length holding its bytes; a COMP-5 item's field holds its
  bytes little-endian (the DBF's own order) whatever the host's, so that a table reads the same on every host
  (`cob_rdd_item_bytes`), and so does a group key's copy of a COMP-5 item it holds whole. So an index orders such a
  group key by the little-endian bytes on every host: the same order everywhere, which on a big-endian host is not
  the order a COBOL comparison of the group (its bytes in the host's order) gives. A group compared as bytes holding a
  native binary item has no order common to all hosts; this one keeps the files the same.
* A file whose records vary in length (`record_min` below `record_max`) has one more field, last: `REC_LENGTH`, an
  `N` field of the digits of `record_max`, each record's length, which READ gives back (`cob_rdd_record_length`).

So `PIC S9(5)V99` holding -123.45 is the field `N 10 2` holding `   -123.45`, which xBase reads as a number. A field's
name comes from the item's data name: letters in upper case, digits, `_` for `-`, at most 10 characters, `F` in front
of a name that does not start with a letter; a name already taken ends in a number instead (`FILLER`, `FILLER2`).
OPEN of an existing table reads its field descriptors in order, in two passes (one takes the widths of its numeric
fields, below; the other compares), and compares its fields with the description: the same numeric fields (width and
decimals) at the same places, and between them character fields over the same bytes (`C`, or the `D` and `L` fields xBase tables
have), however the table and the description split those bytes into fields, since COBOL programs describe one file's
records with different items; anything else is status 39.

A table xBase wrote, or cobcy before numeric fields had their first column, has numeric fields of `Str()`'s natural
width: the integer digits, the sign's column of a signed item, the point and the decimals, one column less than the
fields cobcy makes. OPEN takes such a field for its item (so `PIC S9(5)V99` takes `N 10 2` and `N 9 2`), and the
numeric keys of those items have that width too (xBase's index of the field). Those fields hold numbers only: a WRITE
or REWRITE of a record whose item holds bytes that are no number reading back as the same bytes (the `~` form above)
changes nothing and is status 90, implementor-defined.

A table's header gives its length and a record's in 16 bits: a description of more than 2,046 table fields (the
items, and `REC_LENGTH`), or of a table record (deletion flag and fields) longer than 65,535 bytes, ends the program at
OPEN with a run-time error, as any description a table cannot hold.

A COBOL DELETE sets the record's deletion flag and removes its index entries: the record stays in the table, where an
xBase program sees it deleted (`Deleted()`, and gone under `SET DELETED ON`), and xBase's `PACK` removes it. In a
relative file a deleted record is an empty slot: a WRITE of its number fills it again. A WRITE past the last record of
a relative file adds the slots between as deleted records of blanks, written a chunk of records at a time.

## Numbers of the record

`rdd_record.c` reads an item's number as digits and a sign (`cob_rdd_item_get`) and writes one (`cob_rdd_item_put`)
through `numeric.c`, coblib's one implementation of the storage of numeric items (RUNTIME.md, "Data"): the item's
attributes (`cob_attr`) say how it is stored, a DISPLAY item with its digits and an overpunched or separate sign
(`p` to `y` for a negative digit, the EBCDIC letters read too), a BINARY item big-endian, a COMP-5 item in the
target's order, a PACKED-DECIMAL item with its sign in the last half byte. A write stores as a MOVE does: leading
digits it has no room for dropped, the fraction truncated, an unsigned item's magnitude. An item of blanks reads as
no number (a field of blanks).

The digits a field holds follow from the item's storage: a DISPLAY item's length less its separate sign,
`2 * length - 1` for a packed item, 3, 5, 8, 10, 13, 15, 17 or 20 for a binary item of 1 to 8 bytes. An item holds
at most 38 digits (the digits of an intermediate value of `numeric.c`; a packed item 19 bytes, a binary one 8), its
scale is 0 or more and at most its digits (a `P` picture scaling is not held: the compiler describes such an item,
and every item of another usage, as its bytes), and an alphanumeric item at most 65,535 bytes (`cob_rdd_item_valid`);
a description with another item ends the program at OPEN with a run-time error, as it is the compiler's.

## Indexes

An index is the file named as its table and `.ntx` for the RECORD KEY (`cust.dbf.ntx`), `.ntx1`, `.ntx2`, ... for the
alternate keys in their order: the tables of different names never share an index (`cust.dbf`, `cust1.dbf` and
`cust.dat` have `cust.dbf.ntx`, `cust1.dbf.ntx` and `cust.dat.ntx`). An NTX file is a B-tree of 1024-byte pages; every
binary number is little-endian.

* Page 0, the header: the signature 6 (7: the index has a FOR condition, which coblib does not evaluate), a 16-bit
  counter of changes, the root page's offset, the first free page's offset, the size of an entry (the key's length
  and 8), the key's length and decimals, the entries a page holds (`floor(1022 / (entry + 2)) - 1`, made even) and
  half of that, the key expression's text (bytes 22 to 277), byte 278 1 for a unique index, byte 280 1 for a
  descending one, the condition's text from byte 282, and at bytes 1016 to 1023 xbase's 64-bit counter of changes.
* Every other page: its entry count, an offset (16 bits) per slot, the entries in order and then the free slots, and
  the slots: each the offset of the page of the keys before it (0 in a leaf), the record number and the key. The slot
  after the last entry holds only the page of the keys after all others. A free page has count 0 and the next free
  page in its first slot; new pages come from that list first.
* Adding an entry puts it after the entries of an equal key, so duplicates keep the order they were written in (as
  Clipper's do; an index built by `INDEX ON` has them in record order). A full page gives an entry, through its
  parent, to a sibling with room; else it splits in halves, but at the end of the last page of its level the left
  page keeps all it can, and at the start of the first page the right one does, so that pages filled in order stay
  full. A unique index keeps the first entry of a key.
* An entry to remove is found by its key and record number in one descent when the entries of its key are in record
  order, as appends and `INDEX ON` leave them; a run of a key that the order written put otherwise (a REWRITE that
  gives a record a key others have) is walked from its first entry, so removing all of D such entries costs D^2 / 2
  steps: inherent to keeping duplicates in the order written, which READ NEXT returns.
* Removing an entry of a branch puts the entry before it (the last of a leaf) in its place; a page left under half
  takes entries from a sibling with more than half (an even share of both and the entry between them) or joins it,
  the page freed; a root left empty gives way to its only page. Pages are therefore not always half full (an edge
  page of an in-order split, or both halves of a share with a nearly empty page), as with the reference; every leaf
  stays at one depth.
* A missing index is built from the table when the file opens (any mode, once the indexes that exist were found to
  match): the keys of the records not deleted are sorted (by key, then record number; a unique index keeps the first
  record of a key) and written bottom up in one pass, the layout of xbase's `INDEX ON` (the same bytes; checked
  outside the tests, below). Without the memory to sort, the entries are added one by one.
* OPEN of an existing index compares it with its key: the key's length and decimals, an ascending order, no FOR
  condition, not unique for a key WITH DUPLICATES (an index that is not unique, for a key without them, is taken, as
  coblib keeps the keys unique itself), and its first entry being of a record of the table (not past its end) and
  holding the key of its record (so the index of another key of the same length is not taken; an empty index cannot
  tell); anything else is status 39.
* An open index keeps 32 pages in memory; each COBOL operation that changes the file writes the pages it changed and
  the header (both counters one higher) before it returns, on every path (the entries of deleted records a WRITE,
  REWRITE or DELETE removes while it checks its keys are written even when it then fails with status 21, 22 or 23),
  so a program that ends without CLOSE leaves its indexes whole.
* A WRITE, REWRITE or DELETE that fails part way (a write of the table or of an index fails: status 30) is undone:
  each index keeps the pages the operation read as they were (`cob_rdd_ntx_begin`; at most `COB_RDD_NTX_UNDO`, 128,
  enough for a tree of 15 levels) and writes them back, dropping the pages it added (`cob_rdd_ntx_rollback`), and the
  table gets back its record count, the record's bytes, or its deletion flag, so the file is as it was before the
  operation (the unit checks fail each write of such operations in turn and compare). An operation on a deeper tree
  that fails may be left part way.

### Keys

A key's bytes in its index are made from the record area, so that bytes compare as COBOL compares the keys:

* An alphanumeric key (an alphanumeric or group item) is its bytes, compared as unsigned bytes.
* A numeric key (DISPLAY, BINARY, COMP-5 or PACKED-DECIMAL) is Clipper's key of its number: the number as `Str()`
  writes it in the width of a numeric field (above: the first column, the integer digits, a column for the sign of a
  signed item, the point and the decimals; so `Str()` of the field is the key xBase computes), its blanks and sign
  turned into `0`, and for a negative number each digit d turned into `0x5C - d`. So negative numbers come first, the
  larger ones in magnitude first, and -123.45 in a key of 10 is `,,,,+*).('`. The index records the key's decimals.

START with a length shorter than an alphanumeric key compares that many leading bytes (a leading part of the key, as
ISO 1989 allows); a numeric key is always compared whole.

An index's key expression is the text xBase evaluates to its keys, where one gives the same bytes, in the names the
table gives its fields (those of the program that made the table, or of xBase, not the data names of the program that
builds an index anew): the field's name for a key that is one field (`CUST_ID`, or `BALANCE` for a numeric key of a DISPLAY item), the fields joined with `+`
for a group of fields (character bytes as the table's fields over them, whatever items describe them;
`SUBSTR(NAME,1,4)` for part of a character field, `STRZERO(QTY*100,5)` for an unsigned DISPLAY
item of 5 digits with 2 decimals, which gives zeros where the item holds blanks). Clipper and xbase then keep such an
index up to date as they change the table. No xBase expression gives the bytes of a numeric key of a binary or packed
item (its field holds the raw bytes), of a group holding a signed DISPLAY, binary or packed item, or of part of a
numeric field: their expressions name the fields, and an xBase program should read such a table without that index,
or only read through it. An expression longer than the header's 256 bytes is cut there.

## The interface

The compiler emits a `cob_rdd_desc` per file, a constant (`cob_rdd.h`):

```c
typedef struct cob_rdd_item {   /* an item of the record */
    const char *name;           /* its data name */
    int32_t offset, length;     /* in the record area */
    const cob_attr *attr;       /* its attributes (cob.h): DISPLAY, BINARY, COMP-5 or PACKED-DECIMAL is a number */
} cob_rdd_item;

typedef struct cob_rdd_key {
    cob_rdd_item item;          /* the key item; its index "<table>.ntx", then "<table>.ntx1", ... */
    int32_t duplicates;         /* WITH DUPLICATES */
} cob_rdd_key;

typedef struct cob_rdd_desc {
    const char *name;           /* the table's file name */
    int32_t organization;       /* COB_ORG_RELATIVE or COB_ORG_INDEXED (cob.h) */
    int32_t access;             /* COB_ACCESS_SEQUENTIAL, _RANDOM, _DYNAMIC (cob.h) */
    int32_t optional;           /* SELECT OPTIONAL */
    int32_t record_min, record_max;
    int32_t field_count;
    const cob_rdd_item *fields; /* the elementary items, side by side from 0 to record_max */
    int32_t key_count;
    const cob_rdd_key *keys;    /* the RECORD KEY, then each ALTERNATE RECORD KEY */
    int32_t relative_digits;    /* the RELATIVE KEY item's digits (0: no limit) */
} cob_rdd_desc;
```

(`file.c` fills `name`, `organization`, `access` and `optional` from the file's `cob_file_desc` when it opens the file:
the compiler gives them there only) and calls, with the record area of the file:

```c
int32_t cob_rdd_open(cob_rdd_file **slot, const cob_rdd_desc *desc, int32_t mode);  /* mode: enum cob_open_mode */
int32_t cob_rdd_close(cob_rdd_file **slot);
int32_t cob_rdd_read(cob_rdd_file *file, unsigned char *record, int32_t direction, int64_t *relative);
int32_t cob_rdd_read_key(cob_rdd_file *file, unsigned char *record, int32_t key, int64_t relative);
int32_t cob_rdd_start(cob_rdd_file *file, const unsigned char *record, int32_t key, int32_t relation, int32_t length,
                      int64_t relative);
int32_t cob_rdd_write(cob_rdd_file *file, const unsigned char *record, int32_t length, int64_t *relative);
int32_t cob_rdd_rewrite(cob_rdd_file *file, const unsigned char *record, int32_t length, int64_t relative);
int32_t cob_rdd_delete(cob_rdd_file *file, const unsigned char *record, int64_t relative);
void cob_rdd_finish(void);
```

* `file` is the slot's value: NULL for a file not open, which gives the statuses below.
* `direction` is `COB_RDD_NEXT` or `COB_RDD_PREVIOUS`; `relation` is `COB_RDD_EQUAL`, `_GREATER`, `_NOT_LESS`, `_LESS`,
  `_NOT_GREATER`, `_FIRST` or `_LAST`; `key` is the key's index in `keys` (0 the RECORD KEY), and a random READ or a
  START takes the key's value from its item in the record area. `length` is the size of START's data name (0: the
  whole key).
* `relative` is the RELATIVE KEY's value as an integer: given to a random READ, START, REWRITE, DELETE and a random or
  dynamic WRITE; stored by a sequential READ (`relative` not NULL) and a sequential WRITE.
* A READ fills the whole record area (`record_max` bytes; `cob_rdd_record_length` gives the length of the record
  read); a WRITE or REWRITE of `length` bytes leaves the rest of the record spaces.
* Each returns the FILE STATUS as a number from 0 to 99; the compiler stores its two digits, the AT END phrase runs
  for 10 to 19 and INVALID KEY for 20 to 29.

The file position indicator follows ISO 1989: after OPEN, READ NEXT reads the first record (READ PREVIOUS finds
none); a READ makes the record read the current one (NEXT and PREVIOUS go on from it in the order of the key of
reference); START and a random READ choose the key of reference, and the next READ after START reads the record START
found, whichever way. A READ that finds no record, AT END and a failed START leave the position undefined (the next
sequential READ is 46). WRITE, REWRITE and DELETE leave it where it was. When the record it is on leaves the order of
the key of reference (deleted, or a REWRITE changed that key), the position stays where the record was, anchored to the
records of its key around it (a record of a key written later goes after every record of that key): before the next
record of the key; else after the record of the key before it; else, no record of the key being left, before the key.
READ NEXT then reads the records that followed and every record written since after the position, records of the
same key included, and READ PREVIOUS the record before.

### FILE STATUS

| Status | When |
|--------|------|
| 00 | success |
| 02 | READ: the next record of the key of reference (backward: the previous) has its key; WRITE, or REWRITE changing it: an alternate key WITH DUPLICATES another record has |
| 05 | OPEN of an OPTIONAL file that does not exist: INPUT reads no record, I-O and EXTEND make it |
| 10 | sequential READ past the last (first) record, or of an OPTIONAL file that does not exist |
| 14 | sequential READ of a relative record whose number has more digits than the RELATIVE KEY |
| 21 | sequential access: a WRITE whose RECORD KEY is not above the last written (OPEN EXTEND: the highest in the file); a REWRITE that changes the RECORD KEY of the record read |
| 22 | WRITE of a RECORD KEY or unique alternate key already there, or of a relative record already there; REWRITE to a unique alternate key another record has |
| 23 | random READ, START, random REWRITE or DELETE: no such record |
| 24 | WRITE of relative record 0, or past the digits of the RELATIVE KEY |
| 30 | the system failed to read or write the files (a WRITE, REWRITE or DELETE is then undone, above), or a table is damaged; OPEN OUTPUT made a table or an index it could not write |
| 35 | OPEN INPUT, I-O or EXTEND of a file that does not exist (not OPTIONAL) |
| 37 | OPEN of a file that exists but cannot be opened for that mode (permissions, a directory), or OPEN OUTPUT where a table or an index cannot be made (a directory missing or not writable), as for a sequential file; OPEN OUTPUT checks every file it makes (a file that does not exist made and removed again) before it empties any, so it then changes no file |
| 39 | OPEN of a table whose numeric fields or record length differ from the description, of an index that does not match its key (above), or of a file that is not one |
| 41 | OPEN of a file already open |
| 42 | CLOSE of a file not open |
| 43 | sequential access: REWRITE or DELETE without a READ as the operation before it |
| 44 | WRITE or REWRITE of fewer than `record_min` or more than `record_max` bytes |
| 46 | sequential READ after AT END, a READ that found no record or a failed START |
| 47 | READ or START of a file not open, or open OUTPUT or EXTEND |
| 48 | WRITE of a file not open, open INPUT, or open I-O with sequential access |
| 49 | REWRITE or DELETE of a file not open, or not open I-O |
| 61 | OPEN of a table another OPEN of the run holds (through another SELECT or another name of the file: the same device and inode), which would corrupt it: ISO 2002's file-sharing conflict, cobcy's code for it; the other OPEN goes on unharmed |
| 90 | WRITE or REWRITE into a table whose numeric fields hold numbers only (xBase's widths, above) of a record whose numeric item holds no number |

Not produced: 04 (a table keeps each record's length, or its records all have the record's length; another length is
39 at OPEN), 07 and 38 (`file.c` gives them: WITH NO REWIND, REEL/UNIT; OPEN after CLOSE WITH LOCK), 34 (sequential
files).

## Checks

`tests/unit/rdd_test.c` checks the numbers of every usage and sign and their keys (Clipper's numeric keys order as
their numbers), the table's bytes against the format above (header, descriptors, a character field of 300, records,
deletion flag, end mark), an index's header and page bytes, the B-tree under thousands of entries added in random,
ascending and descending order and removed in random order, unique and duplicate keys of 8 to 250 bytes, its structure
checked after every step (`cob_rdd_ntx_check`: key order, leaves at one depth, entry counts, the free list) and its
cursor and seeks of every kind against a model, closed and opened again half way; freed pages taken again; a
descending index; the bulk build; the limits of items; and the COBOL operations: every START relation (a leading part
of a key too), READ NEXT and PREVIOUS on every key, duplicates in the order written, the position after DELETE and
REWRITE (records written after it included: duplicates of the key deleted from the last, the middle or all of them,
the position on, at, before or after the key, read forward and backward), index entries of deleted records, an index
made anew, indexes that do not match their keys, a failed OPEN OUTPUT that changes nothing, OPEN EXTEND, relative
files with empty slots (9,998 of them before one record), hundreds of OPEN and CLOSE of two files at once with memory
taken between them (none kept), and every status above but 30's write failures. It runs on the host, on i386, on
Windows x64 under Wine, and under qemu for ARM64, ppc32, ppc64, ppc64le and s390x (big-endian: the same bytes).
`tests/unit/file_test.c` checks them through `file.c`, and `tests/exec/keyed_files` from COBOL programs.

Freestanding (`os_linux.c`), memory is a stack of blocks in an arena whose freed blocks give their space back once the
blocks after them are freed too: an open file allocates one block (and the sort of an index made anew one more, freed
at once), so CLOSE gives it back whatever was allocated and freed meanwhile.

Compatibility with xbase (its compiler and runtime, outside this repository's tests) was checked by programs on both
sides: xbase read a table of 3,000 COBOL records written, rewritten and deleted by coblib through its three indexes
(alphanumeric, numeric with duplicates, signed numeric with decimals) in the same order as coblib; its `INDEX ON` of
the table gave the same bytes as coblib's index build for all three; its copy of the table, record by record, gave
the same bytes as coblib's; coblib read a table and indexes that xbase wrote, changed and deleted from, then changed
them with 1,500 WRITE, REWRITE and DELETE operations, and xbase read them in the same order as coblib (and the other
way round with coblib's files changed by xbase).
