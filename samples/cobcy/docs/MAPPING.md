# cobcy: COBOL to ANVIL mapping

This document maps every construct cobcy accepts to the ANVIL IR it builds and the coblib routine
it calls. The run-time library itself (its interface, the file formats and the operating-system
layers) is described in [RUNTIME.md](RUNTIME.md).

## Pipeline

1. `src/scanner.l` (flex) reads the source in lowercase, except inside string literals. A line
   whose first non-blank character is `*` is a comment.
2. `src/parser.y` (bison) is the grammar. Terminals push themselves on a token stack (`util.c`);
   the semantic actions pop what they need and build IR as the program is parsed, into one
   `anvil_module_t` per program.
3. After the procedure division, `codegen.c` verifies the module (`anvil_module_verify`) and
   `anvil_module_codegen` emits assembly for the target chosen with `-arch=` (GNU assembler
   syntax, or HLASM for the IBM mainframe targets).
4. The program is assembled and linked with coblib built for the same target.

Only the public headers are used (`anvil/anvil.h`, `anvil/anvil_opt.h`, `anvil/anvil_debug.h`).
`-O0` to `-O3` select `anvil_ctx_set_opt_level`; `-mcpu=` selects the CPU model through
`anvil_cpu_model_lookup` and `anvil_ctx_set_cpu`.

## Data division

| Construct | IR | Run time |
|-----------|----|----------|
| Integer picture (`9`, `z`, `*`, `$`, `+`, `-` and insertion positions, no point) | `i64` (at most 18 digits held: `COB_INTEGER_DIGITS_MAX`) | edited with `cob_edit_int` |
| Picture with a point, implied `v` or printed `.` | `f64` | edited with `cob_edit_float` |
| Alphanumeric picture (`x`, `a`) | `[n x i8]`, `n` = character positions other than the insertion characters `. , / b 0` | passed as pointer and length (DISPLAY prints `x`, `a` and `9` positions and inserts the others: RUNTIME.md, "Editing") |
| Group item (a level without PICTURE) | `anvil_type_literal_struct` of its members (not packed: the target's data layout aligns them) | written and read member by member |
| Level 01 or 77 item (a 77 item never belongs to the group before it) | internal global `cobol_data_<name>` with a zero initializer (`anvil_const_zero`) | |
| Member access | chain of `anvil_build_struct_gep` from the level-01 global | |
| `VALUE IS` | a MOVE at the start of `main` | as MOVE |
| `FILLER` | a member named `fillerNNN` | |
| `ZERO`, `ZEROS`, `ZEROES` | the constant `i64 0`, picture `9` | |
| `SPACE`, `SPACES` | a string constant of 200 blanks, picture `x(200)` | |
| `USAGE IS DISPLAY` | accepted | |
| `USAGE IS BINARY`, `COMP`, `COMPUTATIONAL`, `INDEX`, `PACKED-DECIMAL` | warning; the storage stays `i64`/`f64` | |
| `SIGN`, `JUSTIFIED`, `SYNCHRONIZED` | warning, ignored | |
| `LINKAGE SECTION` | storage like the working storage (a program has no parameters) | |
| `COMMUNICATION SECTION`, `REPORT SECTION` | warning, ignored | |

Numeric items are binary values in the target's own byte order: they are only loaded and stored
as `i64`/`f64` by the generated code and read or written through `int64_t`/`double` pointers by
coblib, so neither side depends on the order. They never reach a file in binary form: every file
holds their edited text.

Data names are one namespace (as before the port): the same name in two records is an error.

## Program structure

| Construct | IR |
|-----------|----|
| The program | `i32 main()`: the VALUE moves, OPEN OUTPUT of each special name, `cobol_dispatch(0, -1)`, `cob_finish`, `ret 0` |
| Statements before the first paragraph name | paragraph 0, the internal function `i32 cobol_start()` |
| Paragraph `name.` (or `PROCEDURE name.`) | internal function `i32 cobol_paragraph_<name>()`; it returns -1 when control runs off its end |
| Paragraph order | the constant global `cobol_dispatch_next`, an `[n x i32]` table of the paragraph that follows each one in the source |
| `cobol_dispatch(first, last)` | a loop around an `anvil_build_switch` on the paragraph number that calls the paragraph; a returned number is a GO TO target, -1 falls through to the next paragraph in the table, and the loop ends when paragraph `last` falls through or the last paragraph does |
| `GO TO p` | `ret p` (another paragraph), or `br` to the paragraph's first block (the paragraph itself) |
| `PERFORM p` | `call cobol_dispatch(p, p)`: the range ends where `p` ends, wherever its GO TOs lead |
| `PERFORM p n TIMES` | an `i64` counter (`alloca`) and a loop around the call |
| `PERFORM p VARYING x FROM a TO b [BY c]` | `x = a`, then a loop that tests `x <= b` first, calls, and adds `c` (default 1); `b` and `c` are read on each iteration |
| `... VARYING x FROM a [BY c] UNTIL cond` | the same loop on `xor cond, true`; `WHILE cond` (a cobcy extension) on `cond` |
| `AFTER y FROM ...` | an inner loop, initialized on each iteration of the outer one |
| `STOP RUN`, `EXIT PROGRAM` | `call cob_stop_run` (it closes every open file and ends the program with status 0) |

Paragraph functions and the dispatcher keep every control-flow graph reducible: a paragraph that
is performed from a loop and also reached in another way is still one function with one entry.

## Conditions

| Construct | IR / run time |
|-----------|---------------|
| `IF c ... [ELSIF c ...] [ELSE ...].` | `br_cond` to then and else blocks joined at an end block; `ELSIF` is a cobcy extension |
| `AND`, `OR` | `and`/`or` on `i1`; AND binds tighter than OR |
| `(` and `)` around relations | a group combined as one operand of the enclosing AND/OR (one parenthesis per relation side) |
| `=`, `<`, `>`, `>=`, `<=`, `EQUAL TO`, `GREATER THAN`, `LESS THAN` | numeric operands: `cmp_eq`/`cmp_lt`/... on `i64`, or `fcmp` (`oeq`, `olt`, ...; `une` for not equal) after `sitofp` when either is `f64` |
| `NOT` before a relation | the reversed relation |
| Alphanumeric operands | `cob_compare_alnum` (the shorter operand padded with spaces), its sign compared with 0 |
| `IS ALPHABETIC`, `ALPHABETIC-UPPER`, `ALPHABETIC-LOWER` | `cob_is_alphabetic` |

A numeric operand compared with an alphanumeric one is an error.

## Arithmetic

Addition, subtraction and multiplication are `i64` when every operand is an integer item or
literal and `f64` (`sitofp`) as soon as one is a `v` item or a decimal literal. A quotient is `f64`
(`fdiv`), keeping its fraction as COBOL's intermediate results do (`17 / 5` is 3.4), except that a
DIVIDE of integer operands into an integer item without ROUNDED divides in `i64` (`sdiv`, the divisor
-1 replaced by a negation so that `MIN / -1` is not undefined), exact to 18 digits where a double
holds 15. Every store fits the value to the target's picture (`cob_fit_int`; `cob_fit_float` and
`cob_fit_float_int` for a double, which correct its binary error, so `0.29 * 100` stores 29): the
leading digits that do not fit are dropped, the fraction past the target's decimals is truncated
(ROUNDED rounds first), and an unsigned target keeps the magnitude. Results beyond the target's
digits are not reported (no size error except a zero divisor); an `i64` sum or product beyond
the 18 digits an item holds wraps modulo 2^64 before the store fits it. An integer stored into a
`v` item is fitted in `i64` before its conversion, so no fraction digit appears. A COMPUTE works in
`f64` as soon as it divides, and a value of 16 significant digits or more is only approximate in a
double: operands that long lose their last digits (R84). A text of more than 19 significant digits
moved to a `v` item keeps its first 19 (`cob_parse_float`), where COBOL keeps the low-order ones.

| Statement | Result |
|-----------|--------|
| `ADD a TO b c` | `b = b + a`, `c = c + a` |
| `SUBTRACT a FROM b` | `b = b - a` |
| `MULTIPLY a BY b, c` | `b = b * a`, `c = c * a` (`b`, `c` items: a literal there is rejected; a list takes commas) |
| `DIVIDE a INTO b, c` | `b = b / a`, `c = c / a` |
| `DIVIDE a BY b GIVING g` | `g = a / b` (BY needs GIVING) |
| `... GIVING g` | `g = b op a` (the INTO and BY operands as above; one operand before GIVING, which may be a literal) |
| `ROUNDED` (DIVIDE, COMPUTE) | the operation in `f64`, rounded half away from zero to the target's decimals by `cob_round` (the binary error corrected as the store corrects it: `1.005` rounds to 1.01) |
| `DIVIDE ... ON SIZE ERROR s` | `br_cond` on a zero divisor: the division, or `s` |
| `COMPUTE x [ROUNDED] = expr` | precedence climbing over `+ - * /`, parentheses and unary `+ -`; a zero divisor skips the store |

## Data movement

| MOVE | IR / run time |
|------|---------------|
| numeric to numeric | load, convert, store |
| alphanumeric to alphanumeric, literal to alphanumeric | `cob_move_alnum`: left-justified, padded with spaces or truncated |
| integer item to alphanumeric | `cob_move_int_alnum`: the source edited with its picture, every position it prints |
| `v` item to alphanumeric | `cob_move_float_alnum` (an implied point prints nothing: `99v99` 12.5 moves `1250`) |
| alphanumeric to integer / `v` item | `cob_alnum_to_int` / `cob_alnum_to_float` and a store |
| `INITIALIZE items` | numeric members 0, alphanumeric members blanks (`cob_move_alnum` of `" "`) |

## Console

| Construct | Run time |
|-----------|----------|
| `DISPLAY items` | `cob_console()`, then `cob_write_int`/`cob_write_float`/`cob_write_alnum` per elementary item (a group item member by member) and `cob_write_text` for literals (as written; `QUOTE` is `"`), then a newline unless `WITH NO ADVANCING` |
| `DISPLAY ... UPON name` | the same on the file or special name `name` |
| `ACCEPT items` | per item, one input line: a numeric item `cob_accept_int`/`cob_accept_float` (the line read as a MOVE reads text, fitted to the item); another `cob_read_begin`, `cob_read_int`/`cob_read_float`/`cob_read_alnum` on `cob_console()` by position as in a record, `cob_read_end` (the rest of the line skipped) |
| `ACCEPT x FROM DATE`, `DAY`, `DAY-OF-WEEK`, `TIME` | `cob_accept_date` (YYMMDD), `cob_accept_day` (YYDDD), `cob_accept_weekday` (1 to 7), `cob_accept_time` (HHMMSShh) stored in a numeric item |

## Files

| Construct | IR / run time |
|-----------|---------------|
| `SELECT f ASSIGN TO device` and its `FD` | an internal global `cobol_file_<f>` (`ptr`, null: the handle OPEN fills) and a constant `cobol_desc_<f>`, a `cob_file_desc` built with `anvil_const_struct` (file and index names, record signature, print command, organization, access mode) |
| `VALUE OF FILE-ID IS "name"` | the file name (otherwise the ASSIGN device) |
| `ORGANIZATION IS SEQUENTIAL`, `LINE SEQUENTIAL` | text: each record's edited fields and a newline |
| `ORGANIZATION IS RELATIVE [RELATIVE KEY IS k]` | dBASE III file; the key is the record number from 1 |
| `ORGANIZATION IS INDEXED RECORD KEY IS k` | dBASE III file and the index `<k>.ndx`; the key is the key item's edited text |
| `ACCESS MODE IS SEQUENTIAL`, `RANDOM`, `DYNAMIC` | resolved after the whole SELECT, in any clause order: sequential files are sequential; indexed files random (as before the port); relative files as given, sequential by default |
| `FILE STATUS IS x` | warning, ignored |
| `OPEN INPUT`, `OUTPUT`, `EXTEND`, `I-O` | `cob_open(&slot, &desc, mode)` |
| `CLOSE f` | `cob_close(&slot)` |
| `READ f [AT END s]` | random access: `cob_set_key_*` from the key item; `cob_read_begin`, `cob_read_*` per member of the record, `cob_read_end`, then `br_cond` on `cob_at_end` to `s` |
| `WRITE rec [FROM x]` | indexed: `cob_set_key_*`; `cob_write_begin`, `cob_write_*` per member of `x` (or of the record), `cob_write_end` |
| `REWRITE rec [FROM x]` | random access: `cob_set_key_*`; `cob_rewrite_begin`, the members, `cob_write_end` |
| `SPECIAL-NAMES. device IS name.` | a sequential file `name` opened for output at the start of the run; the device `printer` writes the spool file of `-print-spool=` and runs `-print-command=` on it when closed |
| `CALL "name" USING [BY REFERENCE / BY CONTENT] items` | `anvil_func_declare` of `void name(ptr, ...)` and a call with the items' addresses; BY CONTENT passes a copy of an elementary item in an `alloca` (ZERO and SPACE only by content) |

## Differences from the C-generating version

The corpus outputs of the C-generating version were the first expected outputs of the tests.
Where that version did not compile, crashed or contradicted COBOL, the port behaves as COBOL does,
and the expected outputs follow:

* Numeric editing follows COBOL (see RUNTIME.md, "Editing"): `9` prints leading zeros (before,
  blanks), `z` and `*` suppress leading zeros (before, they printed `0`), floating `+ - $`,
  `CR`/`DB`, and `v` prints nothing (before, a `.`). A picture with a printed `.` holds a fraction
  (before, an integer).
* `MULTIPLY a BY b` stores into `b` and `DIVIDE a INTO b` divides `b` by `a` (before, both stored
  into `a`, and INTO meant BY); a literal as the receiving operand, and BY without GIVING, are
  rejected. Four inherited programs used those forms and were rewritten in standard form with the
  same computation (`test02`, `test10`, `prog412`, `arithmetic`); `prog410` and `prog420`, which
  are standard, now give COBOL's results.
* A quotient keeps its fraction (before, integer operands divided as integers), and every store
  fits the value to the target's picture: leading digits dropped, the fraction truncated, an
  unsigned item's magnitude (before, the value was stored whole).
* A numeric item moved to an alphanumeric one moves every position its picture prints (before,
  the last characters of an edited one were lost).
* With GIVING, the second operand of ADD, SUBTRACT, MULTIPLY and DIVIDE INTO may be a literal
  (`DIVIDE 2 INTO 7 GIVING t`); without it, a literal there is rejected.
* A string literal holds any character but a newline, `""` standing for one quote (before, `?`,
  `~`, `&` and others were rejected); the ENVIRONMENT DIVISION may be left out (COBOL-85). A
  syntax error names the token where it was found (before, often the last identifier read).
* A numeric field READ from a record is de-edited by position (the digit positions' digits, the
  sign from `-`, `CR` or `DB`, insertion characters skipped), so a record written with an edited
  picture reads back its value; a numeric ACCEPT reads its line as a MOVE reads text (`12.5` into
  `999` is 12, `123456` is 456, `1.25` into `9v9` is 1.2). Both fit the value to the item (before, the text was parsed without the picture and
  stored whole).
* A signed unedited item (`s999`) moved to an alphanumeric one moves its digits without the sign.
* An ACCEPT reads one input line per item, the rest of a long line skipped (before, the next
  ACCEPT read on from the same line).
* A data or procedure name may start with digits (`100-main`).
* A CALL names an external C function: a name that is not a C identifier, or that starts with
  `cob_` or `cobol_` (the run-time library's and the compiler's own names), is rejected.

* A PERFORM returns when the end of the performed paragraph is reached; a GO TO out of it goes
  on from its target (before, any GO TO ended the PERFORM), and STOP RUN inside it ends the run
  (before, it only ended the PERFORM). `PERFORM p 0 TIMES` runs nothing (before, once), and each
  TIMES loop has its own counter (before, one global counter for every loop).
* `UNTIL a OR b` is negated as a whole (before, each relation was reversed but not the
  connectors).
* Alphanumeric items and literals are compared by content (before, C compared their addresses).
* ROUNDED rounds half away from zero to the target's decimals (before, `(long)(x + 0.5)`: to an
  integer, and toward zero for negative values).
* Numeric literals keep their written value (before, decimal literals were rounded to two
  decimals) and DISPLAY prints literals as written.
* Integer items are 64-bit on every target (before, a C `long`: 32 bits on i386 and ppc32).
* OPEN and CLOSE run every time they are executed (before, code was emitted only when the
  statement was textually the first OPEN or CLOSE of the file); opening an open file or closing a
  closed one is a run-time error. OPEN I-O keeps the file's contents (before, it truncated it).
* A record of a sequential or line sequential file always ends with a newline, and one of a
  relative or indexed file never does (before, this depended on whether an ACCESS clause was
  present).
* Relative files are read and rewritten by RELATIVE KEY; a missing record takes AT END and leaves
  the record area unchanged. A relative file without ACCESS MODE is sequential (before, random).
* A sequential READ reads one line per record: a short line leaves the remaining fields blank, the
  rest of a long line is skipped, and a last line without a newline is still a record (before,
  fields ran on into the next line and the last line took AT END).
* The fields of a written record keep their columns: a field written short (an item ending in a
  NUL) is padded with blanks.
* A level-77 item is never part of the group before it (before, it became its last member).
* Parentheses group relations in conditions (before, they were ignored).
* ACCEPT ... FROM DATE/DAY/DAY-OF-WEEK/TIME, MOVE of an alphanumeric item to a numeric one,
  INITIALIZE and CALL work (before, they referred to missing functions, did not parse or were
  ignored).
* A COMPUTE division by zero leaves the target unchanged (before, the C program trapped).
* The relative and indexed files are real dBASE III files, little-endian on every host; the
  index has a new format (see RUNTIME.md). Files written by the C-generating version are not read.
* The PRINTER spool and command are compiler options; without a command the spool is kept.
* The run-time library installs no signal handlers.

## Not supported

The grammar rejects, or the compiler reports, these: OCCURS, REDEFINES, RENAMES, level 66 and
88 items, COPY, EVALUATE, STRING, UNSTRING, INSPECT, SEARCH, SORT, MERGE, DELETE, START, INVALID
KEY, scope terminators (END-IF, ...), PERFORM ... THRU and inline PERFORM, sections in the
procedure division, the SCREEN SECTION, the identification division's optional paragraphs
(AUTHOR, DATE-WRITTEN, ...), BLANK WHEN ZERO, PICTURE scaling positions (`P`), a floating insertion
string after the decimal point (`$$$.$$`), PROCEDURE DIVISION USING (subprograms), CALL of an identifier,
INITIALIZE ... REPLACING, REWRITE of a sequential file, group MOVE, numeric operands compared with
alphanumeric ones, nested parentheses in conditions, and USAGE as a storage format. The source is
free-form: the fixed format's sequence numbers in columns 1 to 6 are not skipped. The programs in
`tests/unsupported` use them; each must be rejected with the diagnostic its `* expect:` line
names.

## ANVIL limitations met

The port found these in ANVIL (doc/REVIEW.md R83, R84):

* Fixed: a cycle with two entries (a paragraph performed from two loops, in the first design that
  compiled the procedure division into one function) failed code generation; `-O3` did not
  converge on `tests/exec/perform_flow` (the inliner expanded mutually recursive paragraphs without
  end); S/370 register allocation failed on `tests/exec/test09`. `tests/irreducible_loop_regression`
  and `tests/inline_regression` hold the first two.
* Fixed: zero storage is an API (`anvil_const_zero`, used for every item's initial storage, where
  cobcy built an `x(200)` item from 200 `i8` constants), and names are checked: a function or
  global name must be an assembler symbol (cobcy passes the C form of COBOL names), while block
  names may hold any character (the printers' labels replace the others and add the block index).
* Open: decimal types are storage only. `anvil_type_decimal` (packed and zoned) and
  `anvil_const_decimal` describe data, but no operation computes on them or converts them; cobcy
  keeps its binary model, a `v` item a `double` fitted to its picture on every store (R84).

`tests/known_failures` lists the runs open ANVIL defects make fail (none now).
