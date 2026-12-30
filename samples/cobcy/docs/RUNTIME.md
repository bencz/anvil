# coblib, the cobcy run-time library

coblib is the C11 library every cobcy program links with: the conversions between the storage
formats and the fixed-point values the generated code computes with, 128-bit decimal arithmetic,
MOVE, comparison and editing, INSPECT, STRING and UNSTRING, the intrinsic functions, the console,
the files and SORT/MERGE, and the screen ([SCREEN.md](SCREEN.md)). It builds for every target with
a C compiler and its C library.

| File | Contents |
|------|----------|
| `cob.h` | the interface the generated code calls (see below) |
| `cob_internal.h` | declarations shared by the library's sources |
| `numeric.h`, `numeric.c` | reading and storing numeric items of every usage, the 128-bit `cob_decimal` arithmetic, numeric text, what DISPLAY prints for non-DISPLAY items |
| `edit.c` | numeric and alphanumeric editing, de-editing |
| `move.c` | MOVE for every category pair, `cob_replicate` |
| `compare.c` | comparisons and class tests |
| `calendar.c` | the proleptic Gregorian calendar (the compiler checks `-compile-time=` with it too) |
| `date.c` | ACCEPT ... FROM DATE, DAY, DAY-OF-WEEK, TIME |
| `intrinsic.c`, `mathematics.c` | the intrinsic functions; double precision elementary functions without the C library |
| `inspect.c`, `strings.c` | INSPECT; STRING and UNSTRING |
| `call.c` | the program a CALL of an identifier names |
| `io.h`, `file.c` | the console, DISPLAY and ACCEPT, the file statements and FILE STATUS, sequential, line sequential and print files, fatal errors and the end of the run |
| `cob_screen.h`, `term.h`, `term_*.c` | the screen: the model, keys, the VT, Dump and Stream drivers, DISPLAY and ACCEPT of screens ([SCREEN.md](SCREEN.md)) |
| `cob_rdd.h`, `rdd_internal.h`, `rdd_*.c` | relative and indexed files as dBASE III tables with Clipper NTX indexes ([FILES.md](FILES.md)) |
| `sort.c` | SORT and MERGE |
| `util.c` | memory and characters without the C library |
| `os.h`, `os_posix.c`, `os_windows.c` | the operating-system services the rest uses, on POSIX systems and on Windows |

Everything except the `os_*.c` files includes only the freestanding C headers and calls no C
library function. The compiler links `numeric.c`, `edit.c`, `move.c`, `compare.c`,
`mathematics.c` and `util.c` too: it builds the initial image of every record with coblib's own
MOVE, so the bytes are those the run time would store, and takes the digit positions and the scale
of a numeric picture from `cob_picture_scan` (edit.c), the rules editing follows.

## Interface

Each entry point of `cob.h` takes and returns fixed-width types and pointers only, so its signature
is the same on every target; the compiler declares each one with the matching ANVIL function type
(`src/runtime.c`). `cob_stop_run` and `cob_fatal` are noreturn and cold functions, so the paths
reaching them are unlikely. The decimal arithmetic that touches only the `cob_decimal` values its
arguments point to (`cob_decimal_set_int`, `_add`, `_subtract`, `_multiply`, `_divide` and
`_rescale`) declares those effects (`anvil_func_set_effects` with argument memory only), so values
in other memory stay in registers across the calls. The statement of an exception phrase (ON SIZE
ERROR, AT END, INVALID KEY, ON OVERFLOW, ON EXCEPTION) is an unlikely branch
(`anvil_block_set_branch_hint`).

* An item is passed as a `cob_field`: its address, its attributes (`cob_attr`: the category, the
  digits and scale of a numeric item, the sign flags, JUSTIFIED, BLANK WHEN ZERO, DECIMAL-POINT IS
  COMMA, the currency character and the canonical picture of an edited item) and its size. The
  compiler emits the attributes as constants, and the fields of items at fixed addresses too;
  others are built in the function's frame.
* Figurative constants and ALL literals are fields of type `COB_TYPE_ALL`: the pattern, repeated to
  the other operand's size; ZERO carries `COB_FLAG_ZERO`, which a numeric receiver takes as 0.
* A numeric value crosses the interface as an `int64_t` at the item's scale (`cob_get_int`,
  `cob_set_int`), or as a `cob_decimal`: a 128-bit magnitude, a sign and a scale, exact to 38 digits
  (`cob_decimal_*`). A store rounds half away from zero with `COB_STORE_ROUNDED` (else truncates)
  and, with `COB_STORE_SIZE_ERROR`, reports a value whose integer part does not fit the receiver
  and leaves the receiver unchanged; without it the high-order digits are dropped. A division by
  zero or a result past 38 digits makes the decimal invalid: its store is a size error and leaves
  the receiver unchanged.
* `cob_console(0)` is standard output, `cob_console(1)` standard error; a file open for output is a
  DISPLAY target too (the PRINTER special name).
* A file is a `cob_file *` held in the program's slot; each statement returns the FILE STATUS as a
  number and stores its two characters into the file's status item.
* `cob_finish` ends the screen (the terminal given back), flushes the console and closes every
  open file; `cob_stop_run(status)` does the same and ends the run with `status`. A fatal error
  prints a blank line, `Runtime error:`, its message and `!` on standard error (after giving the
  terminal back when the screen holds it, and flushing standard output and the open files) and
  ends the run with status 1.
* Once a screen operation has taken the terminal, the console's DISPLAY and ACCEPT go through the
  screen (SCREEN.md, "The console on the screen").

## Data

* **DISPLAY** items hold a digit per byte. The sign is overpunched on the last digit by default
  (on the first with SIGN LEADING), or a separate `+`/`-` byte with SIGN ... SEPARATE. A positive
  overpunched digit is the digit itself and a negative one the digit plus 0x40 (`0` to `9` become
  `p` to `y`); reading also accepts the EBCDIC-style letters (`{`, `A` to `I` positive, `}`, `J` to
  `R` negative). An unsigned item stores the magnitude.
* **BINARY**, **COMP**, **COMP-4**: big-endian two's complement of 2 bytes for 1 to 4 digits, 4 for
  5 to 9 and 8 for 10 to 18; a store keeps the picture's digits. **COMP-5**: the same sizes in the
  target's byte order, the full binary range (a store wraps to the size). **INDEX** items and index
  names are native 32-bit integers holding the occurrence number.
* **PACKED-DECIMAL**, **COMP-3**: two digits per byte, the last byte's low nibble the sign (C
  positive, D negative, F unsigned; B and D read as negative); an even digit count leaves the first
  high nibble 0.
* **COMP-1**, **COMP-2**: the target's float and double in its byte order: IEEE single and double
  precision, or on the targets of hexadecimal floating point only IBM's short and long forms
  (MAPPING.md). coblib computes with C's `float` and `double` and never with their bits, so the
  same sources serve both: `mathematics.c` takes a number apart with `frexp`'s arithmetic, draws
  its limits from `float.h` (`DBL_MAX`, `DBL_TRUE_MIN`, `DBL_MANT_DIG` and `FLT_RADIX`, `DBL_DIG`,
  `FLT_DECIMAL_DIG`) and makes no infinity or NaN of finite arguments nor a result past `DBL_MAX`
  (hexadecimal floating point has neither, and its overflows and divisions by zero stop the
  program): `exp` and `pow` report a result that has no double, which a function result or an
  exponentiation takes as no value. Its underflows become zero, as hexadecimal floating point gives
  them with the exponent-underflow mask off. coblib is not built for the mainframe targets here
  (ANVIL emits HLASM for them), so this is checked on IEEE targets only. DISPLAY shows a COMP-1 item with
  the fewest digits that give its float back (9 at most), a COMP-2 item with 15 significant digits. A double
  stored into a fixed-point item keeps 16 significant digits, a value within four units in its last
  place of an integer counting as that integer (`0.29 * 100` stores 29).
* A numeric item's value is its digits as an integer at its scale; scaling positions (`P`) give a
  negative scale (`99PPP`) or a scale beyond the digits (`VPP99`).
* Every format but COMP-5, COMP-1, COMP-2, INDEX and POINTER has the same bytes on every target.

## Editing and MOVE

`edit.c` follows COBOL-85's PICTURE editing rules: `9` prints a digit; `Z` and `*` replace leading
zeros by blanks or asterisks; a floating `+`, `-` or currency string (written twice or more, simple
insertion characters inside it or right after it included) suppresses the same way and places its
symbol left of the first digit printed; `,`, `.` (or the reverse with DECIMAL-POINT IS COMMA), `B`,
`0` and `/` insert themselves, or the fill among suppressed digits; `+`, `-`, `CR` and `DB` show the
sign; a zero value under a picture of only suppressing positions prints blanks (asterisks with `*`,
the point kept); BLANK WHEN ZERO prints blanks. De-editing reads the digits of the digit positions
and the sign from `-`, `CR` or `DB`. Alphanumeric editing places the characters in the `A`, `X` and
`9` positions and inserts `B`, `0` and `/`.

`cob_move` implements every MOVE of the standard: alphanumeric and group moves byte by byte (padded
with spaces or truncated on the right, on the left for JUSTIFIED RIGHT; a group sent to a
JUSTIFIED item is aligned too); numeric moves aligned on the decimal point; editing and
de-editing; a numeric item sent to an alphanumeric one as the unsigned digits of its digit
positions, scaling positions on the right as zeros; an alphanumeric or group item sent to a numeric
one read as numeric text (blanks, a sign before or after, digits and one decimal point; for a plain
digit string this is the standard's unsigned integer); ZERO to a numeric item stores 0, an ALL
literal of digits to a numeric or numeric edited item stores the number of the literal repeated
over its digit positions (the point where the receiver's is), and any other figurative constant or
ALL literal fills the receiver's characters (keeping the insertion characters of an alphanumeric
edited one; the number its characters read as for a binary, packed or floating item, which the
compiler refuses SPACE, QUOTE, HIGH-VALUE and LOW-VALUE).

`cob_compare` compares two numeric operands by value, and anything else as characters: the
shorter operand padded with spaces, an ALL pattern repeated, a numeric operand of any usage as the
unsigned digits of its digit positions (P scaling positions as zeros; a function result or a
floating-point item as its integer digits). Class tests: NUMERIC (digits and a valid sign, valid packed nibbles, any binary item),
ALPHABETIC, ALPHABETIC-LOWER, ALPHABETIC-UPPER and user classes (a 256-entry table).

DISPLAY prints a DISPLAY item, a group or an alphanumeric item as its bytes, a figurative constant
as one character, and other items as text: a binary or packed item as its digits with the trailing
overpunched sign of a DISPLAY item, a decimal intermediate (a function result) as an optional `-`,
its integer digits and its fraction after a `.`, a double with 15 significant digits (an exponent
outside 1E-6 to 1E18), a pointer in hexadecimal. ACCEPT reads one input line and moves it to the
item as an alphanumeric sender (a numeric item reads it as numeric text); at the end of the input
the item is unchanged.

## INSPECT, STRING, UNSTRING

INSPECT runs its phrases in one left-to-right pass as the standard says: at each position the
phrases (TALLYING first, then REPLACING) are tried in the order written, and the first that matches
consumes its characters; BEFORE and AFTER INITIAL limit the phrase they follow to a region found in
the original content. A signed numeric DISPLAY item is inspected as its digits (its sign kept).
STRING appends each sender up to its delimiter (or whole) from the POINTER position and reports
overflow; UNSTRING splits at the delimiters (ALL treats a run as one), fills DELIMITER IN and COUNT
IN, adds the receivers filled to TALLYING and reports overflow when characters remain.

## Intrinsic functions

`cob_function` evaluates every COBOL-85 intrinsic function and TRIM (with LEADING/TRAILING). Its
result is a field the library owns, in a ring of slots that `cob_function_reserve` grows: each
program asks, when it starts, for the most function results one statement of its module holds (the
compiler counts them), so every result of a statement stays valid while the statement runs. A
result past 38 digits has no value: its store is a size error (ON SIZE ERROR taken, the receiver
unchanged), its DISPLAY or MOVE a run-time error. Exact results are
`cob_decimal` fields with the zeros ending their fraction dropped (PI and E to 35 digits);
ACOS, ASIN, ATAN, COS, SIN, TAN, EXP, EXP10, LOG, LOG10, SQRT, ANNUITY, PRESENT-VALUE,
STANDARD-DEVIATION and RANDOM are doubles. MEAN, MEDIAN, MIDRANGE and VARIANCE (the population
variance) keep as many decimals as 37 digits allow (the 38th is left for a rounding); VARIANCE is
(n * sum(x^2) - sum(x)^2) / n^2, exact up to that one division. MAX and MIN of alphanumeric arguments return
an alphanumeric result. Dates are integers from 1601-01-01 (day 1); CURRENT-DATE gives no
time-zone offset (`00000`), and WHEN-COMPILED returns the compilation time the compiler passes.
RANDOM is a deterministic generator, reseeded by its argument.

## Files

Every file statement sets the FILE STATUS item to the two-character code of the standard and
returns it: 00, 02, 04, 05 (an OPTIONAL file absent), 07 (no file here is on a reel or rewinds:
CLOSE REEL/UNIT leaves the file open, OPEN and CLOSE WITH NO REWIND do their work), 10 (end), 14,
21 to 24 (keys and boundaries), 30 (a read or write the system failed; a failed read is no end of
file), 34 (a sequential WRITE on a full device; 30 for another write failure, both reported by the
WRITE or CLOSE whose buffer met it), 35 (absent file), 37 (a file that cannot be opened for the mode
or made, a directory included), 38 (closed WITH LOCK, any number of files), 39, 41 to 44, 46 to 49,
61 (OPEN of a table another OPEN of the run holds: ISO 2002's file-sharing conflict, cobcy's code
for it: FILES.md), 90 (a table of xBase's numeric fields: FILES.md). An unsuccessful status ends the run with a fatal error unless the statement handles it
(`COB_HANDLES_AT_END` for 1x, `COB_HANDLES_INVALID_KEY` for 2x, `COB_HANDLES_ERROR` for the
file's own USE procedure, `COB_HANDLES_IN_MODE` shifted by an open mode for a USE procedure of that
mode, which handles the file only while it is open in that mode) or the file has a FILE STATUS item.

* **Sequential** files hold the raw record bytes. A fixed-length file's records all have the
  record area's size (a shorter record written is padded with spaces; a short last record reads
  with status 04). A variable-length file (`COB_FILE_VARIABLE`: RECORD VARYING) precedes each record
  with its length as 4 big-endian bytes. A READ sets the RECORD VARYING DEPENDING ON item; a
  record longer than the record area reads its first bytes with status 04, the rest skipped, and a
  length past the end of the file is status 30.
* **Line sequential** files are text: a WRITE puts the record's bytes and a newline; a READ takes
  one line (a `\r` before the newline dropped) into the record area padded with spaces, the rest of
  a long line skipped (status 04), a last line without a newline still a record; OPEN EXTEND of a
  file whose last line has no newline starts the next record on a line of its own.
* **Print files** (line sequential, or sequential with `COB_FILE_PRINT`: WRITE ... ADVANCING is
  used): AFTER ADVANCING n writes n line feeds before the record (one fewer when the previous line
  has ended: a WRITE BEFORE ADVANCING or without ADVANCING ended it, so its line feed was the
  first of the n and the record still lands n lines below the previous one), BEFORE ADVANCING n
  after it, PAGE a form feed; a WRITE without ADVANCING ends its own line, and CLOSE ends an open
  line. ADVANCING 0 does not advance (ISO 1989): AFTER 0 returns the carriage (`\r`) and prints over
  the line, BEFORE 0 prints and returns the carriage, so the next record prints over the line
  (AFTER 0, or BEFORE, with nothing before it) or AFTER n lands n lines below it; a BEFORE after an
  AFTER ends the AFTER's line first, as GnuCOBOL does. The PRINTER special name writes the spool file and runs the
  print command on it when it closes.
* **Relative and indexed** files are dBASE III tables, an indexed file's keys Clipper NTX indexes,
  which Clipper and xbase read and change ([FILES.md](FILES.md)). `file.c` keeps the FILE STATUS,
  the declaratives and the RELATIVE KEY item, and calls `cob_rdd_*` with the file's
  `cob_rdd_desc` (its name, access and OPTIONAL taken from the `cob_file_desc`); the operations
  return the status. A record's numbers are read and written by `numeric.c`, which every other
  part of coblib uses too.
* **SORT and MERGE**: released records collect in memory chunks; a full chunk is sorted (a stable
  merge sort: equal keys keep their order) and written as a run to a temporary file in the current
  directory (made exclusively under a name no file has, `cobcy-sort-<n>.tmp`); RETURN or GIVING
  merges the runs 16 at a time. Numeric keys compare by value, others by their bytes. USING and
  GIVING open and close their files themselves, GIVING every file it names. The memory a sort holds
  (records and their order arrays) is its chunk size, its own (a SORT in a program an OUTPUT
  PROCEDURE calls has its own); the list of runs grows by doubling. A sort the run leaves open (a
  STOP RUN inside an INPUT or OUTPUT PROCEDURE, a run-time error) is closed at the end of the run
  (`cob_sort_finish`, from `cob_finish` and the run-time error path), its temporary files removed.

## Operating-system layers

`os.h` is the whole dependency on the environment: open, read, write, seek, close, remove and
test a file, run a command, allocate zeroed memory, the local time, and exit; for the screen's VT
driver, whether a descriptor is a terminal, its modes made raw and put back, its size, a read that
waits with a timeout, a monotonic clock, and a function to run when a signal ends the program
([SCREEN.md](SCREEN.md#the-operating-system-layer)), and the Windows console's cells and input
records for the Console driver. Every layer refuses to open a directory as a
file (status 37), create a file exclusively when asked (SORT's work files: a name another process
holds is skipped), give a file's identity (device and inode: a table opened twice is refused,
FILES.md) and handle files past 2 GiB.

* `os_posix.c` uses POSIX (`open`, `fstat`, `stat`, `read`, `write`, `lseek` with a 64-bit `off_t`,
  `unlink`, `access`, `system`, `calloc`, `clock_gettime`, `localtime_r`, `exit`; `isatty`,
  `tcgetattr`, `tcsetattr`, `poll`, `ioctl(TIOCGWINSZ)` and `sigaction` for the screen). It serves
  the host's target on the host (and i386 on an x86-64 host), and the others of x86-64, ARM64,
  PowerPC and s390x linked statically with their C library.
* `os_windows.c` uses the Win32 API: `CreateFileW` (shared for reading, writing and deletion, as a
  POSIX file is, so a file can be removed while it is open; a directory does not open without
  `FILE_FLAG_BACKUP_SEMANTICS`), `ReadFile`, `WriteFile` (`ERROR_DISK_FULL`,
  `ERROR_HANDLE_DISK_FULL` and `ERROR_FILE_TOO_LARGE` are a full device), `SetFilePointerEx`
  (appending seeks to the end before each write), `CloseHandle`, `DeleteFileW`,
  `GetFileAttributesW`, `GetFileInformationByHandle` (the volume's serial number and the file's
  index are the identity), `GetLocalTime`; and the C run time's `calloc`, `_wsystem`, `exit`. A
  descriptor indexes a table of handles, 0 to 2 the standard ones. Paths are UTF-8, converted to
  UTF-16. A console is read and written as UTF-16 (`ReadConsoleW`, `WriteConsoleW`; a character
  split between two writes waits for its last byte), so text shows the same whatever its code
  page; Ctrl+Z at the start of a line ends its input; a file or a pipe takes the bytes as they
  are, a line ending in LF. It serves `x86_64_windows`, built with MinGW-w64.

## Building

The sample's Makefile builds `build/libcob.a` for the host with `os_posix.c` and ANVIL's decimal
routines (`runtime/anvil_decimal.c`, which the compiler's decimal operations call).
`tests/run_tests.sh` builds coblib, those routines included, for each target it runs. The table
gives the run on an x86-64 host; on another host its own target runs on the host with the C
compiler's defaults, and x86-64 and i386 are compiled and assembled only:

| Target | Compiler flags | os layer | Run |
|--------|----------------|----------|-----|
| x86-64 | (clang default) | `os_posix.c` | host |
| i386 | `-m32` | `os_posix.c` | host |
| ARM64 | `--target=aarch64-linux-gnu --sysroot=DIR` | `os_posix.c` | `qemu-aarch64` |
| ppc32 | `--target=powerpc-linux-gnu --sysroot=DIR` | `os_posix.c` | `qemu-ppc` |
| ppc64 | `--target=powerpc64-linux-gnu -mabi=elfv1 --sysroot=DIR`, linked by GNU `ld` (ELFv1) | `os_posix.c` | `qemu-ppc64` |
| ppc64le | `--target=powerpc64le-linux-gnu --sysroot=DIR` | `os_posix.c` | `qemu-ppc64le` |
| m68k | `m68k-linux-gnu-gcc --sysroot=DIR` and DIR's headers, libraries and libgcc (clang has no m68k target) | `os_posix.c` | `qemu-m68k` |
| x86-64 Windows | `x86_64-w64-mingw32-gcc` | `os_windows.c` | Wine |

The qemu targets link statically with the C library of `--sysroot=DIR`, the root of a Linux system
for the architecture (`make test-cross SYSROOTS=DIR` takes `DIR/<arch>`; the Debian packages
`libc6-dev-<arch>-cross`, `libgcc-14-dev-<arch>-cross` and `linux-libc-dev-<arch>-cross` (whose
headers link to `linux-libc-dev`'s, which must be unpacked too) unpacked into one directory are such a
root); without one their programs are compiled and assembled only. `make test-sanitize` builds the unit
checks with clang's AddressSanitizer (leaks included) and UndefinedBehaviorSanitizer on the host. coblib also builds for
`s390x-linux-gnu`, and its unit checks run there under `qemu-s390x` (`--arch=zarch` with an s390x
sysroot); programs for the mainframe targets cannot be linked with it, since ANVIL emits HLASM for
them.

The unit checks (`tests/unit/numeric_test.c`, `file_test.c`, `strings_test.c`) cover the storage
formats byte by byte, rounding and size errors, the 128-bit arithmetic near its limits, editing,
every MOVE category pair, comparisons, class tests, the functions, files of every organization
written and read back with their status codes, SORT and MERGE, INSPECT, STRING and UNSTRING.
`tests/unit/rdd_test.c` checks the tables, NTX indexes and file operations of FILES.md, and
`tests/unit/term_test.c` the screen ([SCREEN.md](SCREEN.md#tests)). They report through the
operating-system layer, so the same programs run on every target.
