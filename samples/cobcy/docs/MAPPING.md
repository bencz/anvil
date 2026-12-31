# cobcy: COBOL to ANVIL mapping

This document maps every construct cobcy accepts to the ANVIL IR it builds and the coblib routine
it calls. The run-time library itself (its interface, the data and file formats and the
operating-system layers) is described in [RUNTIME.md](RUNTIME.md).

## Pipeline

1. `src/source.c` reads a source file into program text: the format of each line resolved,
   comments and the sequence and identification areas dropped, continuation lines joined; each
   character keeps its line number for the diagnostics.
2. `src/lexer.c` cuts the text into tokens (words folded to lowercase, literals, picture strings,
   operators) and applies COPY and REPLACE.
3. The parser (`src/parse*.c`), recursive descent over the tokens, builds a syntax tree per
   program (`src/cobcy.h`). A diagnostic names the file, the line and the token. The data
   division is laid out (`src/layout.c`) before the procedure division is parsed, so names resolve
   as they are read; procedure names resolve at the end of the program.
4. The code generator (`src/cg*.c`) builds one `anvil_module_t` for the source file, verifies it
   (`anvil_module_verify`) and has ANVIL emit assembly for the target of `-arch=` (GNU assembler
   syntax, or HLASM for the IBM mainframe targets).
5. The program is assembled and linked with coblib built for the same target.

Only the public headers are used (`anvil/anvil.h`, `anvil/anvil_opt.h`, `anvil/anvil_debug.h`).
`-O0` to `-O3` select `anvil_ctx_set_opt_level`; `-mcpu=` selects the CPU model through
`anvil_cpu_model_lookup` and `anvil_ctx_set_cpu`.

## Source format

| Construct | Reading |
|-----------|---------|
| Reference (fixed) format | columns 1-6 ignored; column 7 the indicator; program text in columns 8-72; columns 73-80 ignored |
| `*` or `/` in column 7 | a comment line |
| `D` in column 7 | a debugging line: program text WITH DEBUGGING MODE (SOURCE-COMPUTER) or with `-fdebugging-line`, a comment otherwise (a COPY or REPLACE on it too) |
| `-` in column 7 | a continuation line: an open literal runs to column 72 (on every line it is continued from, a middle one too) and resumes after the first quote of the continuation line; a word resumes at its first nonblank character |
| Comment entries (AUTHOR, INSTALLATION, DATE-WRITTEN, DATE-COMPILED, SECURITY, REMARKS) | run to the next paragraph of the IDENTIFICATION DIVISION (its name and a period), a division header or END PROGRAM; a line that only starts with one of those words is part of the entry |
| Free format (`-free`, or chosen) | the whole line is program text |
| `*>` (both formats) | a comment to the end of the line |
| `*` first on a line | a comment line in free format (cobcy's extension: so a free-format expression cannot continue on a line that starts with `*`; put the operator at the end of the line before, or `*>` comments); in fixed format when it stands in column 8 (cobcy's extension: area A, where no statement starts); elsewhere in area B it is program text (`* B` continues an expression) |
| `>>D` first on a line (both formats) | a debugging line (ISO 2002): the rest of the line is program text WITH DEBUGGING MODE, a comment otherwise |
| `>>SOURCE [FORMAT] [IS] FIXED / FREE` | the format of the lines that follow; other `>>` directives are ignored with a warning |
| Tabs | advance to the next multiple of 8 columns |
| `"..."` `'...'` `X"..."` `Z"..."` `N"..."` literals, `&` | doubled quotes stand for one; hexadecimal; a NUL appended; national read as alphanumeric; `"a" & "b"` joins literals |

Without `-fixed` or `-free` the format is chosen per file: fixed when every line has blanks or
digits in columns 1-6 and a blank or an indicator in column 7, free otherwise (a line starting in
column 1 makes a file free). A fixed-format file has no identification area (its lines are read to
their end) when one of its program lines runs past column 80, or would be cut at column 72 inside a
word (text in both columns 72 and 73) or inside a literal the next line does not continue, unless at
least half of its lines reach column 73 (an identification area on every line, as in the NIST
suite). The test programs inherited from the C-generating version, written from column 9 with some
lines past column 72, are read that way.

| Construct | Lexer |
|-----------|-------|
| `COPY name [OF/IN library] [SUPPRESS] [REPLACING a BY b ...].` | the copybook `name` (a word or a literal) is looked for next to the including file, then in each `-I` directory, under the name as read (a word in lowercase, the lexer folding words; a literal as written), then in uppercase, with the extensions `.cpy`, `.cbl`, `.cob` or none; `library/name` first when a library is given. Its tokens replace the statement; COPY nests |
| REPLACING operands | pseudo-text (`==...==`), a word, a literal, or an identifier (qualified, subscripted); text replaced is not scanned again |
| `LEADING ==a== BY ==b==`, `TRAILING` | part of a word replaced |
| `==:TAG:==` | a colon-delimited tag is replaced wherever it stands in a word (`:TAG:-ID`) |
| `REPLACE a BY b ... .` / `REPLACE ALSO a BY b ... .` / `REPLACE LAST OFF.` / `REPLACE OFF.` | applies to the tokens that follow (after COPY); ISO 2002's stack of sets: ALSO pushes a set (a text matches the newest set first), LAST OFF pops the newest, OFF ends them all, a REPLACE without ALSO replaces the whole stack |

## Program structure

| Construct | IR |
|-----------|----|
| A program | function `i32 symbol(params...)` returning RETURN-CODE (or its RETURNING item); external for an outermost program, internal for a nested one |
| PROGRAM-ID | the symbol: lowercase, other characters than letters and digits as `_` (`SUB-PROG` is `sub_prog`), an `_` before a leading digit; names starting with `cob_` or `cobol_`, and `main`, are rejected; two outermost programs whose names make one symbol are an error, and a name must not be a C library symbol (`memset`), as programs are not prefixed for C callers |
| The main program | the first program of the source (unless `-no-main`): `i32 main()` sets an internal flag, calls it with null arguments, then `cob_finish`; the program reads and clears the flag on entry, so it knows it was not called |
| Several programs in a file | each a function; a program without END PROGRAM in the file contains no program, so the program after it is a separate one (it takes none of its SPECIAL-NAMES and sees none of its GLOBAL items) |
| Nested programs (END PROGRAM) | internal functions; a CALL from a program finds the programs it contains, the COMMON programs contained in its ancestors, itself when RECURSIVE, and the outermost programs of the file |
| GLOBAL items and files | visible in the programs nested inside (their storage is module globals) |
| `IS INITIAL` | on every entry: the files the program left open closed, the working storage copied back from its initial image, ALTERed GO TOs back as written, and the programs it contains set to start so at their next entry |
| CANCEL of a program of the source | closes the files it left open and sets its flag; its next entry starts it as an INITIAL program's does |
| LINKAGE SECTION, `PROCEDURE DIVISION USING` | each USING item a `ptr` parameter, the item's storage; `BY VALUE` items an `i32` (an item of 4 bytes or less) or `i64` parameter stored into a stack copy (a one-character alphanumeric item takes the byte); a CALL passes a numeric value of the parameter's width (a literal of few digits to an 8-byte parameter is widened) |
| `PROCEDURE DIVISION RETURNING x` | `x` in the frame; its value is returned as the C `int` result, so `x` is an integer item of at most 9 digits |
| RETURN-CODE | a per-program COMP-5 S9(9) item; returned on EXIT PROGRAM and GOBACK, the exit status of STOP RUN; a CALL stores the callee's result there (or into RETURNING) |
| LOCAL-STORAGE SECTION | a stack area copied from the record's initial image on every entry |

## Data division

| Construct | Storage |
|-----------|---------|
| Level 01 or 77 item of the WORKING-STORAGE | an internal global `[n x i8]`, 8-aligned, initialized with the record's image |
| `01 b REDEFINES a` | `a`'s storage, extended to the larger record |
| FD and SD records | one global record area per file, the size of its longest record, initialized to spaces; every record of the file is that area |
| LINKAGE items | the parameter (null when not passed) |
| Index names (`INDEXED BY`) | an internal 4-byte global each, the occurrence number (initially 1) |
| Item addresses | the record's base plus the item's offset, plus `(subscript - 1) * occurrence size` per table level, as `gep i8` |
| Reference modification `x(a:b)` | the address plus `a - 1`, the length `b` (or the rest); the result is alphanumeric |
| OCCURS DEPENDING ON | a group ending with the table has the size up to the current count; a receiving group whose DEPENDING ON item is part of it (MOVE, and the implicit MOVEs of READ INTO, RETURN INTO and the FROM of WRITE, REWRITE and RELEASE) takes its maximum size |
| Level numbers, OCCURS, sizes | a level below the one before it must be the level of an item still open (ISO 1989: `03` after `05` and `10` under items of level `05` is an error); OCCURS 0 is an error (only OCCURS 0 TO n DEPENDING ON has a minimum of 0); an integer of the source has at most 9 digits; an item with its occurrences is at most 1 GiB |

Sizes follow RUNTIME.md, "Data": DISPLAY one byte per position (a separate sign one more),
BINARY/COMP/COMP-4 and COMP-5 2, 4 or 8 bytes by digits, PACKED-DECIMAL/COMP-3 `digits / 2 + 1`,
COMP-1 4, COMP-2 8, INDEX 4, POINTER the target's pointer size. COMP-1 and COMP-2 hold the target's
float and double, which coblib reads and writes as C's: IEEE 754 binary32 and binary64, or on the
targets of hexadecimal floating point only (s370, s370_xa and s390, whose ANVIL format is HFP) IBM's
short and long hexadecimal forms, as IBM's COBOL keeps them; their VALUE clauses are encoded in that
format (`anvil_ctx_encode_float`), with a warning for a value the format cannot hold, which becomes
its largest magnitude (`anvil_ctx_float_fits`: a literal of at most 18 digits stays within every
format's range today). A group is the bytes of its items
(REDEFINES overlays them, OCCURS repeats them); SYNCHRONIZED aligns a binary, float, index or
pointer item to its size (8 at most) from the start of the record, slack bytes before it, and pads
a table element to that alignment. USAGE and SIGN written on a group apply to its items (SIGN to
its signed ones).

| Construct | Initial image (`record_image`, built with coblib's MOVE) |
|-----------|---------|
| `VALUE literal` | the literal moved to the item, but an alphanumeric literal is placed as it is, left-justified: VALUE ignores editing, JUSTIFIED and BLANK WHEN ZERO |
| `VALUE` on a group | the literal moved to the group's bytes |
| No VALUE | as INITIALIZE would: spaces in alphabetic and alphanumeric items, zero in numeric ones (edited too), zero bytes in pointers and index items |
| A table element | its first occurrence copied to the others, unless a group VALUE set them |
| `VALUE ALL literal`, figurative constants | the pattern repeated |

| Construct | Notes |
|-----------|-------|
| PICTURE | `A X 9 S V P Z * + - $ CR DB . , B 0 /`, repetitions; categories alphabetic, alphanumeric, alphanumeric edited, numeric, numeric edited; 18 digit positions at most; DECIMAL-POINT IS COMMA and CURRENCY SIGN canonicalized (RUNTIME.md) |
| SPECIAL-NAMES | an empty paragraph (SOURCE-COMPUTER., OBJECT-COMPUTER., SPECIAL-NAMES. alone) is taken; CLASS and SYMBOLIC CHARACTERS ordinals are 1 to 256; CURRENCY SIGN is no digit, no letter of pictures and of CR/DB (A B C D L N P R S V X Z, either case), no space and no punctuation of pictures and the language (`* + - , . ; ( ) " / =`) |
| `66 x RENAMES a [THRU b]` | an alias of the bytes of `a` (to the end of `b`): `a`'s category, or a group |
| `88` items, `VALUE[S] a [THRU b] ... [WHEN SET TO FALSE IS c]` | conditions on the item above; SET ... TO TRUE moves the first value, SET ... TO FALSE the WHEN SET TO FALSE value (without one it is an error) |
| JUSTIFIED RIGHT, BLANK WHEN ZERO | attribute flags (an unsigned numeric DISPLAY item without scaling positions and with BLANK WHEN ZERO is numeric edited; a signed or P-scaled one is rejected) |
| OCCURS DEPENDING ON | the table ends its record: an item after it is an error |
| FILLER | items without a name |
| Names | resolved by qualification (`a OF b IN c`, a file name qualifying its records); an ambiguous name is an error |

## Procedure division

All paragraphs of a program are blocks of its function, in source order, a paragraph falling
through to the next and a section to the next section.

| Construct | IR |
|-----------|----|
| Paragraph, section | a start block and an end block; the end block of a paragraph (and of the section after its last paragraph) checks whether a PERFORM range ends there |
| `GO TO p` | `br` to `p`'s start |
| `GO TO p1 ... pn DEPENDING ON x` | `switch` on `x`; other values go on |
| `PERFORM p [THRU q]` (a user word after PERFORM is a procedure name, even one an item shares, unless TIMES follows it: the count of an inline PERFORM) | the PERFORM stack in the frame (1024 entries): the current range end and a return number pushed, the range end set to `q`'s end (a section's for a section), `br` to `p`; at each range end, when the current range end is this one, a shared block pops the entry and `switch`es on the return number back after the PERFORM. A range reached by fall-through or GO TO runs on past its end; a GO TO out of a range leaves its entry pending; nested and recursive PERFORMs return in order. More than 1024 pending PERFORMs is a fatal error |
| `PERFORM ... n TIMES` | a counter in the frame |
| `UNTIL c` / `WITH TEST AFTER` | the test before or after each iteration |
| `VARYING x FROM a BY b UNTIL c AFTER y ...` | COBOL-85's order (ANSI X3.23-1985 / ISO 1989:1985, section VI 6.20.4 PERFORM, general rule 10(d), page VI-114; COBOL-74 set the inner variable first): when an inner condition is true, the variable above is augmented, then the inner one set back to its FROM value (which may use the new outer value), then the outer condition tested; with TEST AFTER the conditions follow the body, innermost first. The CCVS85 test PFM-TEST-F4-23 of NC201A checks it (`AFTER PFM-B1 FROM PFM-A1`: 6 iterations) |
| Inline `PERFORM ... END-PERFORM` | the same loops around the statements; `EXIT PERFORM` leaves it, `EXIT PERFORM CYCLE` goes to the next iteration |
| `EXIT PARAGRAPH`, `EXIT SECTION` | `br` to the paragraph's end block, or the section's last paragraph's (so a PERFORM of that paragraph returns there) |
| `EXIT` | nothing |
| `EXIT PROGRAM` | `ret` when the program was called; nothing in the main program |
| `GOBACK` | `ret`, or STOP RUN in the main program |
| `STOP RUN [RETURNING x]` | `cob_stop_run(RETURN-CODE)` |
| End of the procedure division | as GOBACK |
| `NEXT SENTENCE` | `br` to the end of the sentence; in IF, ELSE and SEARCH WHEN it is the whole branch (COBOL-85): a statement with it is an error |
| `ALTER p TO [PROCEED TO] q` | `p`, a paragraph of one GO TO, gets a global state: its GO TO `switch`es on it; ALTER stores the number of `q` (a GO TO without a target that no ALTER has set is a fatal error) |
| `DECLARATIVES`, `USE AFTER [STANDARD] ERROR/EXCEPTION PROCEDURE ON files / INPUT / OUTPUT / I-O / EXTEND` | sections of the function, performed after an I/O statement whose status is unsuccessful and not handled by its own AT END or INVALID KEY: the file's own USE section, or the one for the mode the file is open in (for OPEN, the mode it opens in, `cob_file_open_mode` otherwise). Control reaching the end of the declaratives otherwise is a fatal error |

## Conditions

| Construct | IR / run time |
|-----------|---------------|
| `AND`, `OR`, `NOT`, parentheses | evaluated left to right, stopping once decided (blocks and a `phi`) |
| An arithmetic expression without a value in a relation (a division by zero, a result past 38 digits: ISO 1989's EC-SIZE) | a run-time error |
| `EVALUATE` | each subject evaluated once before the WHEN phrases (a function or arithmetic expression into a temporary: a decimal, or the function's result field), each WHEN object compared with it |
| Relation of two numeric operands (items, literals, ZERO, numeric functions, arithmetic expressions) | by value: `i64` compares after aligning the scales when 18 digits hold both, else `cob_decimal_compare` |
| Any other relation | `cob_compare` (alphanumeric, padded with spaces; a numeric integer as its digits; groups; figurative constants); two group, alphanumeric or alphabetic operands of one size known at compile time compare as their bytes, ANVIL's block compare (`character_order`: the native collating sequence, no padding); an arithmetic expression compared with a nonnumeric operand is an error |
| `[NOT] =, <, >, <=, >=, <>, EQUAL TO, GREATER THAN [OR EQUAL TO], LESS THAN [OR EQUAL TO]` | |
| Abbreviated combined relations (`a = 1 OR 2`, `a > b AND NOT < c`) | the last subject and operator carried over |
| `IS [NOT] NUMERIC / ALPHABETIC / ALPHABETIC-LOWER / ALPHABETIC-UPPER / class-name` | `cob_is_numeric`, `cob_is_alphabetic`, `cob_is_class` (CLASS clauses of SPECIAL-NAMES: literals, ranges, ordinal numbers) |
| `IS [NOT] POSITIVE / NEGATIVE / ZERO` | a numeric relation with 0 |
| Condition names | the conditional variable (with the name's subscripts) compared with each value or range |
| Switch status names (`SWITCH-n IS m ON STATUS IS a OFF STATUS IS b`) | constants: no switch is set, so ON is false and OFF true |

## Arithmetic

A numeric value is an integer and a scale known at compile time. While every intermediate result
provably fits 18 digits it is an `i64` computed inline (operands read with `cob_get_int`, a load for
a COMP-5 item at an aligned address, or ANVIL's `anvil_build_decimal_to_int` for a PACKED-DECIMAL item
of 18 digits at most without P positions; scales aligned by multiplying by powers of ten); otherwise,
and for every division and power, the operands become `cob_decimal`s (`cob_decimal_set_field` /
`set_int`) computed by coblib exactly to 38 digits. COMP-1 and COMP-2 operands and function results
enter as decimals too. A store is `cob_set_int` / `cob_decimal_get_field` with the ROUNDED and SIZE
ERROR options, an inline store into an aligned COMP-5 item, or `anvil_build_decimal_from_int` into
such a PACKED-DECIMAL item at the value's scale without ROUNDED or SIZE ERROR. ANVIL's decimal
operations call `runtime/anvil_decimal.c`, linked into coblib, and are the SystemZ family's `CVB`,
`CVBG` and `CVDG` where those take the item (doc/MAINFRAME.md, "Decimal arithmetic");
`tests/exec/packed_arithmetic` runs them. An expression used as an integer (a
subscript, a reference modification, a count) is its integer part, truncated: inline, or
`cob_decimal_get_integer` for a decimal (a run-time error when it has no value or passes 64 bits).

| Statement | Result |
|-----------|--------|
| `ADD a b ... TO x y` | the sum of the senders computed once, then `x = x + sum`, `y = y + sum` |
| `ADD a b ... [TO c] GIVING x y` | `x = y = a + b + ... + c` |
| `SUBTRACT a b FROM x` / `... FROM c GIVING x` | `x - (a + b)`, `c - (a + b)` |
| `MULTIPLY a BY x` / `... BY b GIVING x` | `x * a`, `a * b` |
| `DIVIDE a INTO x` / `a INTO b GIVING x` / `a BY b GIVING x` | quotients with the receiver's decimals (one more with ROUNDED), truncated |
| `... REMAINDER r` | `dividend - divisor * quotient`, the quotient truncated to the quotient receiver's decimals, the operands evaluated once; not stored when the quotient has a size error; `r` is numeric or numeric edited, as every receiver of a result (a literal after GIVING is an error) |
| `COMPUTE x = expr` | `+ - * / **`, unary plus and minus, parentheses; unary operators bind tighter than `**`, which groups left to right (`2 ** 3 ** 2` is 64, `-2 ** 2` is 4); a quotient keeps 18 decimals (more when a receiver needs them; a COMP-1 or COMP-2 receiver of DIVIDE GIVING takes them too); a sum, product or quotient past 38 digits drops decimals before it loses its integer part |
| `ADD/SUBTRACT CORRESPONDING a TO/FROM b` | each pair of elementary numeric items with the same names and qualifiers under the two groups (no REDEFINES, OCCURS, RENAMES or FILLER), each with its own size error |
| `ROUNDED` | half away from zero |
| `ON SIZE ERROR`, `NOT ON SIZE ERROR` | on every arithmetic statement: a result whose integer part does not fit a receiver's digits (a COMP-5 receiver: its size), a division by zero, a power with no real result; the receivers with an error are left unchanged and the others stored. Without the phrase the high-order digits are dropped (also when the receiver's decimals leave fewer integer digits than the result has), and a division by zero leaves the receiver unchanged |
| `**` | an integer exponent, of any size, is exact (to 38 digits: `(-1) ** 1001` is -1; a negative exponent whose power passes 38 digits gives 0); another goes through `double` |
| Receivers | numeric or numeric edited items (an index name takes the integer part) |

## Data movement

| Statement | IR / run time |
|-----------|---------------|
| `MOVE a TO x y` | `cob_move` for each receiver (RUNTIME.md, "Editing and MOVE"); a numeric literal is sent as its digits (a negative one with a separate leading sign). A move of bytes with both sizes known at compile time (a group receiver from any sender but a figurative constant or a pointer, or an alphanumeric or alphabetic receiver, not JUSTIFIED, from a group, alphanumeric or alphabetic sender) is ANVIL's block move of the shorter size and a fill of spaces, and a one-character figurative constant (SPACE, ZERO, QUOTE, HIGH-VALUE, LOW-VALUE, ALL of one character) into such a receiver is a block fill (`move_bytes`); the module registers `memcpy`, `memmove`, `memset` and `memcmp` for the sizes ANVIL does not expand |
| `MOVE CORRESPONDING a TO b` | each pair of corresponding items (one of them elementary), addressed inside the groups as written (subscripts included) |
| `INITIALIZE x [WITH FILLER] [REPLACING category [DATA] BY v ...]` | every elementary item but FILLER (unless WITH FILLER), REDEFINES and index items: spaces into alphabetic, alphanumeric and alphanumeric edited items, zero into numeric and numeric edited ones, or the REPLACING value for the categories named (the others unchanged); a table's other occurrences are copies of its first (`cob_replicate`) |
| `SET i TO v`, `SET x TO i` | the occurrence number stored (`i64` arithmetic) |
| `SET i UP/DOWN BY n` | added |
| `SET name TO TRUE` / `TO FALSE` | the condition name's first value, or its WHEN SET TO FALSE value, moved to its variable |
| `SEARCH t [VARYING v] [AT END ...] WHEN c ...` | a loop from the index's current value to the table's current count (its DEPENDING ON item, or OCCURS), testing the conditions in order; VARYING another index or item steps it too |
| `SEARCH ALL t WHEN k = v AND ...` | a binary search (a KEY tested needs every KEY declared before it tested, ISO 1989: else an error): the KEY items in the order the table declares them, ascending or descending, each compared three-way (`cob_decimal_compare` or `cob_compare`) |
| `INSPECT` | `cob_inspect_init`, then per phrase its regions (`cob_inspect_before/after`) and `cob_inspect_tally` (after `cob_inspect_tally_target`), `cob_inspect_replace` or `cob_inspect_converting`, then `cob_inspect_finish`; REPLACING and CONVERTING operands whose sizes are known must be of one size (CHARACTERS BY one character) |
| `STRING` | at least one sender; `cob_string_init` (target, POINTER), per sender `cob_string_delimited` and `cob_string_append`, `cob_string_finish` (overflow) |
| `UNSTRING` | at least one receiver; `cob_unstring_init`, `cob_unstring_delimiter` per delimiter, `cob_unstring_into` per receiver (DELIMITER IN, COUNT IN), `cob_unstring_finish` (TALLYING, overflow) |
| `ON OVERFLOW`, `NOT ON OVERFLOW` | on the returned flag |

## Console

| Construct | Run time |
|-----------|----------|
| `DISPLAY a b ... [UPON name] [WITH NO ADVANCING]` | `cob_display` per operand, then `cob_display_end`; a numeric literal prints as written. UPON SYSOUT, CONSOLE, CRT or their mnemonic names: standard output; SYSERR: standard error; a PRINTER mnemonic: its spool file |
| `ACCEPT x [FROM CONSOLE / SYSIN / mnemonic] [[NOT] ON EXCEPTION ...]` | `cob_accept`: one input line; at the end of the input the item is unchanged and ON EXCEPTION taken |
| `ACCEPT x FROM DATE [YYYYMMDD] / DAY [YYYYDDD] / DAY-OF-WEEK / TIME` | `cob_accept_from`; NOT ON EXCEPTION (no exception) |

## Files

| Construct | IR / run time |
|-----------|---------------|
| `SELECT f ASSIGN TO name` and its FD | an internal slot global (`ptr`, null while closed), the record area, and a constant `cob_file_desc`: the name (an ASSIGN literal, or a word: an item of that name holding the file name, or the word itself; VALUE OF FILE-ID wins: a literal, or a data name whose item holds the name, its blanks trimmed, at each OPEN), the record area field, the FILE STATUS, RECORD VARYING DEPENDING ON and RELATIVE KEY fields, for a relative or indexed file a constant `cob_rdd_desc` (below), organization, access, the shortest record and flags (OPTIONAL, VARIABLE for RECORD VARYING, PRINT when a WRITE uses ADVANCING) |
| `ORGANIZATION [IS] SEQUENTIAL / LINE SEQUENTIAL / RELATIVE / INDEXED`, `ACCESS [MODE] SEQUENTIAL / RANDOM / DYNAMIC`, `RECORD KEY`, `ALTERNATE RECORD KEY [WITH DUPLICATES]`, `RELATIVE KEY`, `[FILE] STATUS`, `SELECT OPTIONAL` | in any order |
| `BLOCK CONTAINS`, `LABEL RECORDS`, `DATA RECORDS`, `RECORDING MODE`, `CODE-SET`, `RESERVE`, `PADDING`, `RECORD DELIMITER`, `I-O-CONTROL` | read and ignored |
| `RECORD CONTAINS n [TO m]`, `RECORD IS VARYING IN SIZE [FROM n] [TO m] DEPENDING ON x` | the record sizes; varying records are VARIABLE |
| `OPEN mode f [WITH NO REWIND] ...` | `cob_open(&slot, &desc, mode, handled)` (WITH NO REWIND adds `COB_OPEN_NO_REWIND`: status 07) |
| `CLOSE f [REEL/UNIT] [WITH LOCK / NO REWIND]` | `cob_close` |
| `READ f [NEXT/PREVIOUS] [RECORD] [INTO x] [KEY IS k]` | `cob_read`: NEXT for sequential access or READ NEXT, by key for random access or a dynamic READ without NEXT (key `k` of an indexed file); INTO moves the record area (or the file's only record) when the READ succeeds |
| `WRITE r [FROM x] [BEFORE/AFTER ADVANCING n LINES / PAGE / mnemonic]` | a mnemonic of TOP or C01 advances to the next page, of CSP not at all (0 lines), of C02 to C12 (a carriage-control tape's channels) to the next page with a warning; of another device it is an error. FROM moves `x` to `r` as a MOVE does (a record holding its OCCURS DEPENDING ON object receives at its longest; RELEASE FROM and REWRITE FROM alike); `cob_write` with the record's size (its current size with OCCURS DEPENDING, or the RECORD VARYING DEPENDING ON value) |
| `REWRITE r [FROM x]`, `DELETE f`, `START f [KEY IS rel k]` | `cob_rewrite`, `cob_delete`, `cob_start` (the key number and, for a leading part of a key, its length) |
| `AT END / NOT AT END`, `INVALID KEY / NOT INVALID KEY` | status class 1 / 2, and success (below 10); AT END of a READ by key acts as INVALID KEY; a READ by key of an absent OPTIONAL file gives 23 |
| `SORT sd ON ASCENDING/DESCENDING KEY k ... [WITH DUPLICATES IN ORDER] [COLLATING SEQUENCE IS a] INPUT PROCEDURE p / USING f ... OUTPUT PROCEDURE q / GIVING f ...` | `cob_sort_init` with the keys (fields of the SD record) and their directions, the input procedure performed or `cob_sort_using`, the output procedure performed or `cob_sort_giving` (each record written to every GIVING file), then `cob_sort_close`; equal keys keep their order; COLLATING SEQUENCE is read and ignored |
| `MERGE sd ON ... USING f1 f2 ... OUTPUT PROCEDURE / GIVING` | the same, every input given by USING: the inputs, in order already, sorted stably, so records of equal keys come in the order USING names their files |
| `RELEASE r [FROM x]`, `RETURN sd [INTO x] AT END ...` | `cob_sort_release`, `cob_sort_return` |
| `SPECIAL-NAMES. PRINTER IS name.` | a line sequential file opened for output when a program that declares it starts: the spool file of `-print-spool=`, with `-print-command=` run on it when closed |

A relative or indexed file is a dBASE III table, each key of an indexed file a Clipper NTX index
([FILES.md](FILES.md)). Its `cob_rdd_desc` lists the fields of its longest record description:
each elementary item a field, an OCCURS table one field of its bytes, the bytes between items
(SYNCHRONIZED slack) FILLER fields; a DISPLAY, binary or packed item whose scale lies within its
digits is held as a number (its attributes, `cob_attr`, say how it is stored), any other item as
its bytes. The keys are the RECORD KEY and the ALTERNATE RECORD KEYs, items of the file's record
outside tables (a group key is alphanumeric); the RELATIVE KEY's integer digits bound the record
numbers.

Other file gaps: a line sequential REWRITE needs the length of the line read; SORT GIVING ignores
the GIVING file's RECORD VARYING DEPENDING ON item.

## Intrinsic functions

`FUNCTION name [(arguments)] [(a:b)]` evaluates its arguments to fields (an arithmetic expression
into a decimal; `table(ALL)` is every occurrence of a table of fixed size), stores their addresses
in an array in the frame and calls `cob_function(code, count, arguments)`, whose result field is an
operand like any other: numeric (exact decimal or double) or alphanumeric (RUNTIME.md, "Intrinsic
functions"). Every COBOL-85 function is available, and TRIM (with LEADING or TRAILING). An argument
without a value (an arithmetic expression with a division by zero or a result past 38 digits: ISO
1989's EC-ARGUMENT-FUNCTION) is a run-time error; DATE-TO-YYYYMMDD and DAY-TO-YYYYDDD give 0 for a
year or a window's end outside 1700 to 9999, and CHAR takes its ordinal modulo 256.
WHEN-COMPILED is passed the compilation time in UTC (offset `+0000`, hundredths `00`): the time of
the clock when cobcy reads it, or the one `-compile-time=YYYYMMDDHHMMSS` gives (a day the date
functions take, 1601 to 9999), which makes a compile reproducible. DATE-TO-YYYYMMDD and
DAY-TO-YYYYDDD take the optional window and the year it counts from (the current year by
default). A comma separates arguments, so `MAX(A, (B + 1))` is two arguments. A statement may hold
any number of function results: each program reserves, when it starts, as many result slots as its
module's largest statement holds (`cob_function_reserve`). A result past 38 digits (FACTORIAL(40),
a SUM that overflows) has no value: its store is a size error (ON SIZE ERROR taken, the receiver
unchanged), its DISPLAY or MOVE a run-time error. An arithmetic expression without a value used as an
integer (a subscript, a reference modification, a count) is a run-time error, as in a relation.

## Screen section

coblib's screen runtime ([SCREEN.md](SCREEN.md)) shows the screens; `src/cg_screen.c` emits its
calls.

| Construct | IR / run time |
|-----------|---------------|
| A SCREEN SECTION item and the items it contains | a writable global table of `cob_screen_item`, one entry an item in order (a group, a literal: VALUE or FROM literal, or a field: a PIC with FROM, TO or USING), made when a statement first uses it |
| `LINE` / `COLUMN` `[NUMBER] [IS] [PLUS \| +] n`, `FOREGROUND-COLOR` / `BACKGROUND-COLOR n`, `PROMPT [CHARACTER] [IS] c` | the entry's members; an identifier is stored into the entry by each statement, before the call |
| `HIGHLIGHT`, `LOWLIGHT`, `REVERSE-VIDEO`, `UNDERLINE`, `BLINK`, `BLANK SCREEN`, `BLANK LINE`, `ERASE EOL / EOS / SCREEN`, `BELL` (`BEEP`), `AUTO` (`AUTO-SKIP`), `SECURE` (`NO-ECHO`), `REQUIRED` (`EMPTY-CHECK`), `FULL` (`LENGTH-CHECK`), `UPPER`, `LOWER`, `JUSTIFIED`, `BLANK WHEN ZERO` | the entry's flags (`COB_SCREEN_*`) |
| `FROM x`, `TO y`, `USING z` | the `cob_field` of the item, stored into the entry by each statement (a subscripted or LINKAGE item too); a field is an item of its own picture: it shows a MOVE of FROM into it, and what is typed MOVEs from it to TO |
| `DISPLAY screen [AT LINE l COLUMN c \| AT position]` | `cob_screen_display(table, count, l, c)`; an item inside a screen takes its groups' clauses; NOT ON EXCEPTION (a DISPLAY has no exception) |
| `ACCEPT screen [AT ...] [TIMEOUT [AFTER] s \| BEFORE TIME h] [ON EXCEPTION ...]` | `cob_screen_accept(table, count, l, c, milliseconds, &cursor_line, &cursor_column)`; the status into the CRT STATUS item; ON EXCEPTION when it is not 0 |
| `DISPLAY x y ... [AT ...] [LINE l] [COLUMN c] [WITH attributes]` | the phrase words COBOL-85 does not reserve (FULL, AUTO, BELL, PROMPT, SECURE, ...) are data names when they name an item, unless WITH comes before them; a table of the operands (literals, and items as fields of their own picture, a binary, packed or overpunched number as digits after a separate sign), one `cob_screen_display`; an AT position, or an absolute LINE or COLUMN, starts a new table placed anew |
| `ACCEPT x [AT ...] [WITH attributes, UPDATE] [TIMEOUT ...]` | a table of one field TO x (FROM x too with UPDATE), `cob_screen_accept` |
| `ACCEPT OMITTED` | `cob_screen_key`: a key waited for, its status |
| `ACCEPT x FROM LINES / COLUMNS / ESCAPE KEY` | `cob_screen_lines`, `cob_screen_columns`, `cob_screen_status`; NOT ON EXCEPTION |
| `CRT STATUS IS s`, `CURSOR IS c` (SPECIAL-NAMES) | `s` (an integer of 4 digits or more) takes each ACCEPT's status; `c` (LLCC, or LLLCCC for 6 digits) gives where the cursor starts and takes where it ended |
| `-screen=vt \| dump \| stream \| auto` | the generated main calls `cob_screen_driver` (auto: VT on a terminal, else Stream) |

AT `position` is an item or literal of 4 digits (LLCC) or 6 (LLLCCC). Plain DISPLAY and ACCEPT
(the console) go through the screen once a screen operation has taken the terminal: DISPLAY at
its cursor, on a line of its own after a screen's DISPLAY or ACCEPT, the screen scrolling past its
last line; ACCEPT a line typed there, echoed. The tests run their screens under the Dump driver
(`-screen=dump` in `<program>.flags`, the keys in `<program>.stdin`, a form feed for each
snapshot).

## Extensions of cobcy

* `ELSIF c` in an IF: ELSE IF without its own END-IF.
* `PERFORM ... VARYING x FROM a TO n [BY b]` (UNTIL x > n) and `VARYING x FROM a [BY b] WHILE c`
  (UNTIL NOT c).
* `READ record-name` reads the record's file.
* A MOVE of SPACE, QUOTE, HIGH-VALUE or LOW-VALUE to a numeric DISPLAY or numeric edited item
  fills its characters (an implementor's choice: ISO 1989 has these constants for alphanumeric
  receivers); to a BINARY, COMP-5, PACKED-DECIMAL, COMP-1 or COMP-2 item, which has no characters,
  it is a compile-time error. An ALL literal of digits moved to a numeric or numeric edited item
  is the number of the literal repeated over its digit positions (`MOVE ALL "1"` to a `9V99` item
  stores 1.11).
* `STOP literal` (obsolete) displays the literal and goes on.
* An item name may start with digits (`100-main`), and a paragraph name may be a number.

## Not supported

* ALPHABET clauses other than NATIVE, STANDARD-1 and STANDARD-2, and PROGRAM COLLATING SEQUENCE
  (rejected); COLLATING SEQUENCE in SORT and MERGE (ignored).
* Bounds: subscripts and reference modification are not checked. A literal passed BY CONTENT is
  a copy of its own size.
* A GO TO out of a PERFORM range leaves its return point pending (the standard's rule); a loop that
  does so on every iteration ends with "PERFORM nested too deeply" after 1024 of them.
* LINAGE and END-OF-PAGE; the COMMUNICATION and REPORT SECTIONs; ENTRY; SET ADDRESS OF; SET of a
  switch; subscript ALL outside function arguments and for tables of variable
  size; national (`N`) pictures.
* EXTERNAL items and files: the clause is read (with a warning), but the item is the program's own.
* USE FOR DEBUGGING (rejected: USE takes EXCEPTION or ERROR); a section's priority number
  (segmentation) is read and ignored, every section being resident.
* A RECORD KEY WITH DUPLICATES (COBOL-85 keeps the prime key unique; only an ALTERNATE RECORD KEY
  takes duplicates): rejected.
* A containing program's GLOBAL LINKAGE items; USE GLOBAL procedures (rejected).
* CALL of an identifier finds only the programs of the source file and the programs other CALLs of
  the file name by a literal; a CALL by a literal of a program that is not linked fails at link
  time (ON EXCEPTION is never taken for it). CANCEL resets only programs of the same source file
  (their working storage, and their GO TO statements as written: ALTER undone), and finds a program
  named by an identifier as CALL does.
* Of the screen: OCCURS in the SCREEN SECTION (rejected); Microsoft COBOL's `ACCEPT (line, column)` and `DISPLAY (line, column)`, EXHIBIT,
  the X/Open three-byte CRT STATUS, a COMP-1 or COMP-2 item on the screen, and a reference-modified
  one.
* PRINTER output (SPECIAL-NAMES) spools to `/tmp/cobol.prn` and runs `lpr -h` on it unless
  `-print-spool=` and `-print-command=` say otherwise (an empty command prints nothing).

`tests/unsupported` holds programs that must be rejected, each with the diagnostic its
`* expect:` line names.

## Differences from the C-generating version

The corpus outputs of the C-generating version were the first expected outputs of the tests.
Where that version (and the first ANVIL port of it) contradicted COBOL, cobcy behaves as COBOL
does and the expected outputs follow:

* Storage is COBOL's: a DISPLAY item holds its digits and an overpunched sign, and DISPLAY prints
  those bytes (the standard transfers usage DISPLAY data unchanged). `arithmetic`, `editing` and
  `numeric_io` show negative values with their last digit overpunched (`-17` in `S9(5)` is
  `0001w`) and positive ones without a separate sign (before: a `-` or a blank in front).
* Working storage without VALUE starts as INITIALIZE leaves it (spaces and zeros), so DISPLAY of a
  group shows the spaces of fields never written (`test02`, `test09`: trailing blanks; before, a
  NUL byte ended the text).
* `MOVE ZERO` to an alphanumeric item fills it with zeros, and `MOVE SPACES` to a numeric item
  fills it with spaces (`moves`; before, `0` followed by spaces, and 0000).
* VALUE does not edit: `PIC XX0 VALUE "ab"` holds `ab ` (`editing`; before, `ab0`).
* SEQUENTIAL files hold records, not lines: `test07`'s output file is fifty 56-byte records
  without newlines, and `test05` reads its card file as 80-byte records (its input file is now in
  that form; before, both were text lines).
* A line read short leaves the rest of the record area blank: a numeric field of an empty line is
  blank (`short_lines`; before, 000).
* A random WRITE to a relative file uses the RELATIVE KEY: `relative_io/1_write.cob` now sets it
  before each WRITE (before, the WRITE appended whatever the key held).
* `call`: BY REFERENCE passes the item's storage, so the C helpers work on the digits of a
  `PIC 9(4)` item (before, an `int64_t`), and return the RETURN-CODE.
* The programs of `tests/unsupported` that used what is now supported became execution tests
  (`inst`, `prog501`, `rewrite_sequential`, and `prog426`, whose COMPUTE continues on a line
  starting with `*` in area B, which the earlier reader took for a comment) or are covered by the
  new ones (`call_hyphen`, `floating_after_point`, `level88`, `scaling_picture`, `using_division`);
  the others name their new diagnostics.

These hold since the first port: numeric editing as COBOL edits; MULTIPLY and DIVIDE store into
their receivers (four inherited programs rewritten in standard form); a quotient keeps its
fraction; stores fit the picture; literals keep their written value; PERFORM returns at the end of
its range wherever control went; `UNTIL a OR b` is negated as a whole; alphanumeric items compare
by content; ROUNDED rounds half away from zero; integers are 64-bit on every target; OPEN and
CLOSE run every time; parentheses group conditions; a level-77 item belongs to no group; the
run-time library installs signal handlers only while the screen's VT driver holds the terminal
(SCREEN.md), to give it back before the signal acts; the PRINTER spool
and command are options.

## Conformance

The NIST COBOL-85 suite (CCVS85 version 4.0, `newcob.val`) was run on x86-64 at `-O0` from a
temporary directory, every module of the nucleus and of the modules below in one run (2026-12-08),
the operator-run `M` modules left out. The X-cards were replaced as EXEC85 does for this system
(the report file, the computer name `COBCY`, switches `SWITCH-1` to `SWITCH-8`, the class ordinals
and the other values of its tables; every other `XXXXXnnn`, and `XXXXDnnn` and `XXXXPnnn`, the file
`xnnn.dat`); of the option lines (a letter in column 7) those for implemented switches (`A`) and the
shorter keys (`U`) were kept and the others commented out; the copybooks were written to a library
directory given with `-I`; the data cards after a program were its standard input. NC and IF
modules ran in a directory each; IC modules with every other IC module compiled with `-no-main` and
linked in (but those that do not link, which CALL a program the suite lacks); SM, SQ, ST, RL and
IX modules in order in one directory per module class, as they read each other's files (a module
with an OPTIONAL file in a directory of its own). Counting the modules that print a report:

| Modules | Count | Not compiled | With a report | Tests passed | Tests failed |
|---------|-------|--------------|---------------|--------------|--------------|
| NC (nucleus) | 83 | 3 | 80 | 4158 of 4175 | 6 |
| IF (intrinsic functions) | 42 | 6 | 36 | 636 of 636 | 0 |
| SM (COPY, REPLACE) | 15 | 0 | 15 | 290 of 295 | 1 |
| IC (inter-program communication) | 43 | 4 | 18 | 180 of 197 | 17 |
| SQ (sequential files) | 74 | 0 | 74 | 480 of 492 | 6 |
| ST (sort and merge) | 36 | 2 | 28 | 235 of 257 | 22 |
| RL (relative files) | 32 | 0 | 32 | 1827 of 1832 | 0 |
| IX (indexed files) | 39 | 4 | 35 | 389 of 392 | 2 |

"Tests passed" counts the tests a report shows as executed successfully, of all it counts
(deleted and inspected ones included). The modules that do not compile use PROGRAM COLLATING
SEQUENCE (NC215A, NC219A, six IF modules, IX210A, IX214A, IX215A), SET of a switch (NC174A),
EXTERNAL files (IC227A), USE GLOBAL (IC233A, IC234A), a CALL of a program that does not exist,
which fails at link time (IC222A), an X-card for a number this setup replaces by a file name (ST117A), an alphabet as a
SORT's COLLATING SEQUENCE (ST139A) or a picture of scaling positions alone (`PIC P`, IX110A). The
modules without a report are IC subprograms run alone (they expect their caller's arguments) and
ST modules whose input another run leaves. The failures left: NC211A and NC254A expect switches an
operator sets; IC203A and IC226A test CANCEL of separately compiled programs and EXTERNAL data; ST
and SQ tests depend on files and settings of the EXEC85 run; IX205A and IX206A test SAME RECORD
AREA, which cobcy reads and ignores.

## ANVIL limitations met

The port found these in ANVIL (doc/REVIEW.md R83, R84):

* Fixed: a cycle with two entries (a paragraph performed from two loops, in the first design that
  compiled the procedure division into one function) failed code generation; `-O3` did not
  converge on mutually recursive functions; S/370 register allocation failed on `tests/exec/test09`.
  `tests/irreducible_loop_regression` and `tests/inline_regression` hold the first two. The present
  design compiles every program into one function whose PERFORM return switch makes irreducible
  control flow; it compiles and runs on every target at every level.
* Fixed: zero storage is an API (`anvil_const_zero`), and names are checked: a function or global
  name must be an assembler symbol, while block names may hold any character.
* Fixed: on targets whose 64-bit values are word pairs (i386, 32-bit PowerPC, S/390), a 32-bit
  value sign-extended to 64 bits read its width through a pointer into the vreg table after
  growing it, and could emit an invalid same-width extension (`tests/exec/edge_rules` at `-O2` on
  i386; `tests/pair_lowering_regression` holds it).
* Open: decimal types are storage only (R84): cobcy keeps its fixed-point arithmetic outside the
  IR, in `i64` and coblib's 128-bit decimals.

`tests/known_failures` lists the runs open ANVIL defects make fail (none now).
