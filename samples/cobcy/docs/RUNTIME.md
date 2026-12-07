# coblib, the cobcy run-time library

coblib is the C11 library every cobcy program links with: numeric editing and conversion, the
console, sequential, relative and indexed files, and the date and time items. It builds for every
target with a C compiler, hosted (with the C library) or freestanding (system calls only).

| File | Contents |
|------|----------|
| `cob.h` | the interface the generated code calls (see below) |
| `cob_internal.h` | declarations shared by the library's sources and its unit test |
| `edit.c` | numeric editing, exact fixed-point formatting of doubles, text to number |
| `data.c` | MOVE, comparison, class tests, the calendar and the ACCEPT FROM date and time items |
| `file.c` | the console, buffered streams, OPEN/CLOSE, record and field I/O, run-time errors |
| `dbf.c` | relative and indexed data files (dBASE III) |
| `index.c` | the key index of indexed files |
| `os.h` | the operating-system services the rest uses |
| `os_posix.c` | those services on a hosted POSIX C library |
| `os_linux.c` | those services as Linux system calls, with the process entry point, for freestanding programs on AArch64, PowerPC (32-bit, 64-bit ELFv1 and ELFv2) and z/Architecture |

Everything except the two `os_*.c` files includes only the freestanding C headers (`stdint.h`,
`stddef.h`, `stdbool.h`) and calls no C library function.

## Interface

Each entry point of `cob.h` takes and returns fixed-width types (`int32_t`, `int64_t`,
`double`, pointers), so its signature is the same on every target; the compiler declares each
one with the matching ANVIL function type (`src/runtime.c`).

* Integer items are `int64_t`, items with an implied point `double`, alphanumeric items a
  pointer and a length (not NUL-terminated). A NUL byte ends an alphanumeric item's displayed
  text: storage a program never wrote is zero.
* Pictures are passed expanded and in lowercase (`"9,999v99"`), NUL-terminated; numeric
  pictures are at most `COB_NUMERIC_PICTURE_MAX` (128) characters, which the compiler enforces.
* `cob_console()` is the console: standard input for reads, standard output for writes.
* A file is a `cob_file *` held in the program's slot: `cob_open(&slot, &desc, mode)` fills it,
  `cob_close(&slot)` clears it, and any other use of a closed file is a run-time error.
* `cob_finish` flushes the console and closes every open file; `cob_stop_run` does the same and
  ends the program with status 0.
* A run-time error prints `Runtime error:` and the message on standard error (after flushing
  standard output) and ends the program with status 1.

## Editing

`cob_edit_int` and `cob_edit_float` follow COBOL's numeric editing (ISO 1989, the PICTURE
clause's editing rules); the digit positions before and after the decimal point, and whether a
picture is signed, come from `cob_picture_scan` (`cob.h`), which the compiler uses too.

* `9` prints a digit: the integer part right-aligned (leading digits that do not fit are
  dropped), leading zeros printed.
* `z` and `*` print a digit, but a leading zero they hold prints a blank (`*`: an asterisk), up to
  the first nonzero digit, a `9` or the decimal point. A floating `+`, `-` or `$` (written twice or
  more) suppresses the same way, its first occurrence holding no digit, and the character prints
  on the last suppressed position before the number.
* `,`, `/`, `0` and `b` (a blank) insert themselves, or the fill character among suppressed zeros.
* `.` prints the decimal point; `v` marks it and prints nothing. The fraction is the value rounded
  half to even to the picture's decimals (`cob_format_fixed`; a stored value is already fitted).
* A single `+` prints `+` or `-`, a single `-` prints `-` or a blank, `cr` and `db` print `CR` or
  `DB` for a negative value and blanks otherwise; `s` prints `-` or a blank (the sign shown
  separately).
* A zero value under a picture whose digit positions all suppress prints blank throughout, its
  sign and currency symbols too; with `*` it prints asterisks, the decimal point kept. Insertion
  characters before the first digit print themselves unless the picture suppresses (`0999` with 5
  prints `0005`).
* In an alphanumeric picture `x`, `a` and `9` take the item's characters; `b` prints a blank, `0`
  and `/` insert themselves.

`cob_fit_int`, `cob_fit_float` and `cob_fit_float_int` (a double into an integer item) fit a value
to an item before it is stored: the leading digits past the picture's dropped, the fraction past
its decimals truncated, the magnitude kept for an unsigned item. A double holds a decimal value
only approximately, and a product or quotient adds an error of the same order: a scaled value
within four units in its last place of the next integer counts as that integer (`0.29 * 100` is
28.999999999999996, stored as 29), at most a quarter, so that a digit truncated from a value of 15
significant digits or the half ROUNDED adds is not taken for binary error. The leading digits are dropped exactly (the remainder of the
double by the power of ten, each subtraction exact) up to 22 digits; an integer item holds at most
18 (`COB_INTEGER_DIGITS_MAX`). An infinity or NaN is stored as it is into a `v` item and as 0 into
an integer item. From 2^50 up (16 significant digits) a double has no digit to spare for the
decimal fraction it stands for: it is truncated as it is, and values that long are approximate
(R84). A `v` item of more than 22 decimals is stored as it is. `cob_round` (ROUNDED) rounds half
away from zero with the same correction (`1.005` to two decimals is 1.01, though the double is
1.00499999999999989...); a value from 2^52 up, an integer already, stays as it is. An infinity or
NaN cannot be edited: printing one is a run-time error.

`cob_format_fixed` reproduces `printf("%*.*f")` exactly without the C library: the double is
expanded as an exact binary fraction in a small arbitrary-precision integer, scaled by the power
of ten and rounded half to even, so every target prints the same digits.

A numeric field READ from a record is de-edited by position (`de_edit`): its printed positions
read, the digits of its digit positions taken (a blank one is 0; the last 18 kept), insertion
characters skipped, the picture's decimals the last digits, a `-`, `CR` or `DB` making it negative.
A numeric ACCEPT (`cob_accept_int`, `cob_accept_float`) reads one input line as text, as a MOVE of
an alphanumeric item does; a group ACCEPTed reads its fields by position, the console line a record
(`cob_read_begin`, `cob_read_end`). Both store the value fitted to the item. A MOVE of a numeric item to an alphanumeric one moves its edited text; an
unedited item (`9`, `s`, `v` only) moves its digits without the sign. Text to number
(`cob_alnum_to_int`, `cob_alnum_to_float`, a MOVE of an alphanumeric item to a numeric one):
leading blanks, an optional sign, then digits, the last 18 kept for an integer (and for a double
a fraction and an exponent). Up to 19
significant digits are kept; a double whose digits fit in 53 bits with a power of ten up to
10^22 is correctly rounded, others are scaled step by step. On an x87 FPU (i386 without SSE2)
double rounding may change the last bit.

## Files

* **Sequential and line sequential** files are text: each record's fields edited with their
  pictures (a field written short padded to its picture's width), then a newline. A READ takes
  one line: the fields position by position, blank after the line's end, then the rest of the
  line and its newline; a last line without a newline is still a record. AT END is a READ that
  starts at the end of the file.
* **Relative and indexed** files are dBASE III data files: a 32-byte header (version 3, the date
  of the last update as years since 1900, month and day, the record count as a 32-bit integer, the
  header length and the record length as 16-bit integers), a 32-byte descriptor per field (name,
  type `C` or `N`, length, decimals; from the compiler's record signature), the byte 0x0D, then
  fixed-length records: a status byte (`' '`, or `'*'` for a deleted record, which a sequential
  READ skips) and the fields' edited text. WRITE appends a record; a relative READ or REWRITE
  with random access uses the record number in the RELATIVE KEY item (from 1).
* **The index** of an indexed file (`<key>.ndx`) maps each key, the key item's edited text, to
  its record number. It is read into memory by OPEN and written back by CLOSE: the bytes `CBYX`,
  a 16-bit version (1), the 16-bit key length, the 32-bit entry count, four reserved bytes, then
  the entries in ascending key order, each the key bytes and a 32-bit record number from 0. A
  WRITE with a key already present is a run-time error; a READ of a missing key takes AT END.
* A READ that finds no record (AT END) leaves the record area unchanged.

Every multi-byte number in these files is little-endian and written byte by byte
(`cob_put_le16`, `cob_put_le32` and their readers in `cob_internal.h`), whatever the host's byte
order: the same program writes the same bytes on x86, ARM64, big-endian PowerPC and
z/Architecture, and reads files written on any of them.

* **OPEN** modes: INPUT reads an existing file; OUTPUT creates or truncates it (a relative or
  indexed file gets a new header and an empty index); EXTEND appends, creating the file if
  needed; I-O reads and writes an existing file. A file whose print command is set (the PRINTER
  spool) runs `command name` after CLOSE and is removed when the command succeeds.

## Operating-system layers

`os.h` is the whole dependency on the environment: open, read, write, seek, close, remove and
test a file, run a command, allocate zeroed memory, the local time, and exit.

* `os_posix.c` uses POSIX (`open`, `read`, `write`, `lseek`, `unlink`, `access`, `system`,
  `calloc`, `clock_gettime`, `localtime_r`, `exit`). It serves the host targets (x86-64, i386).
* `os_linux.c` makes Linux system calls directly (`openat`, `read`, `write`, `lseek`, `close`,
  `unlinkat`, `faccessat`, `clock_gettime`, `exit_group`) with the convention of each
  architecture (an error is a negative result; PowerPC's CR0.SO convention is converted), takes
  memory from an 8 MiB arena (freeing reuses only the most recent block), gives UTC as local
  time, cannot run commands, and defines `_start`, which calls `main` and exits with its result.
  A program linked with it also needs `memcpy`, `memset` and `memmove` and the compiler's
  helpers for 64-bit division on 32-bit targets; the tests take them from `bench/ir/qemu`.

## Building

The sample's Makefile builds `build/libcob.a` for the host with `os_posix.c`.
`tests/run_tests.sh` builds coblib for each target it runs:

| Target | Compiler flags | os layer | Run |
|--------|----------------|----------|-----|
| x86-64 | (clang default) | `os_posix.c` | host |
| i386 | `-m32` | `os_posix.c` | host |
| ARM64 | `--target=aarch64-linux-gnu -ffreestanding` | `os_linux.c` | `qemu-aarch64` |
| ppc32 | `--target=powerpc-linux-gnu -ffreestanding` | `os_linux.c` | `qemu-ppc` |
| ppc64 | `--target=powerpc64-linux-gnu -mabi=elfv1 -ffreestanding` | `os_linux.c` | `qemu-ppc64` |
| ppc64le | `--target=powerpc64le-linux-gnu -ffreestanding` | `os_linux.c` | `qemu-ppc64le` |

coblib also compiles for `s390x-linux-gnu` with `os_linux.c`, and its unit checks pass there
under `qemu-s390x`; programs for the mainframe targets cannot be linked with it, since ANVIL
emits HLASM for them.

`tests/unit/coblib_test.c` checks the editing, the exact formatting, the conversions, the
calendar, the dBASE header, field descriptor and index bytes, and writes and reads an indexed and
a relative file. It reports through the library's console, so the same program runs hosted and
freestanding.
