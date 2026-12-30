# cobcy

cobcy is a COBOL compiler built on ANVIL. It reads a COBOL-85 source file (reference or free
format, with COPY and REPLACE), parses it into a syntax tree, lays out its data as COBOL lays it out
and builds ANVIL IR for it with the public API; ANVIL emits assembly for any of its targets, and the
program links with coblib, cobcy's run-time library. It started as Mike Sharov's 1996 COBOL-to-C
compiler (MIT license, see `LICENSE`); the front end and the library have since been rewritten.

The language is the COBOL-85 nucleus with the common extensions: the four divisions with their
optional paragraphs, levels 01-49, 66, 77 and 88, OCCURS (DEPENDING ON, INDEXED BY, KEY),
REDEFINES, every PICTURE and USAGE (DISPLAY, BINARY, COMP-3, COMP-5, COMP-1, COMP-2, INDEX,
POINTER), sections and paragraphs with the standard PERFORM, nested and separately compiled
programs, every arithmetic statement with ROUNDED and SIZE ERROR, MOVE, INITIALIZE, INSPECT,
STRING, UNSTRING, SEARCH, SET, EVALUATE, the intrinsic functions, sequential, line sequential,
relative and indexed files with FILE STATUS and USE procedures, SORT and MERGE, and the SCREEN
SECTION with the extended DISPLAY and ACCEPT (AT a line and column, CRT STATUS, CURSOR).
[docs/MAPPING.md](docs/MAPPING.md) maps each construct to the IR and the run-time routines and lists
what is not supported; [docs/RUNTIME.md](docs/RUNTIME.md) describes coblib, and
[docs/FILES.md](docs/FILES.md) its relative and indexed files: dBASE III tables with Clipper NTX
indexes, which Clipper and xbase programs read and change, and [docs/SCREEN.md](docs/SCREEN.md)
its screen: the SCREEN SECTION's DISPLAY and ACCEPT on a terminal (VT), as text for tests (Dump)
or as plain text (Stream).

## Building

Requires a C11 compiler. From this directory:

```sh
make            # ./cobcy and build/libcob.a (coblib for the host); builds libanvil first
make test       # coblib unit checks, the execution corpus on the host (skipped, saying so, where cobcy has no
                # target for the host: macOS, Linux s390x) and the linkage of each mainframe target name
make test-cross SYSROOTS=DIR # the corpus on every target but the host's: i386, Windows x64 (Wine), ARM64, ppc32, ppc64, ppc64le
                # and m68k (qemu-user, with the C library of DIR/<arch>: RUNTIME.md, "Building"), x86 assembled only on
                # another host, and the mainframe targets, built with -g (--debug)
make test-sanitize # coblib unit checks under AddressSanitizer (leaks included) and UndefinedBehaviorSanitizer
make test-debug # the host corpus built with -g: the same runs, and -g changes no instruction
make test-all   # test, test-sanitize, test-debug and test-cross
make clean
```

From the repository root, `make cobcy`, `make test-cobcy` and `make test-cobcy-cross` do the same.

## Using it

```sh
./cobcy -o hello.s hello.cob                       # assembly for the host
cc -o hello hello.s build/libcob.a && ./hello
./cobcy -arch=ppc64 -O2 -o hello.s hello.cob       # another target
./cobcy -arch=zarch -o hello.asm hello.cob         # HLASM for z/Architecture
./cobcy -arch=x86_64_windows -o hello.s hello.cob  # Windows x64 (link with coblib built with os_windows.c)
./cobcy -no-main -o sub.s sub.cob                  # a subprogram linked with its callers
```

Options: `-o file`, `-arch=` or `--target=` (`x86_64`, `x86_64_windows`, `x86`, `arm64`, `ppc32`, `ppc64`,
`ppc64le`, `m68k`, `s370`, `s370_xa`, `s390`, `zarch`; the host by default, under the conditions of
`tests/platform/host_target.h`: none on macOS and Linux s390x, whose programs cobcy has no form for, nor on another
system, x32, AArch64 ILP32 or big-endian ELFv2 PowerPC 64; for the mainframes also a name of architecture, system
and linkage: `s370-mvs`, `s370xa-mvs`, `s390-mvs`, `zarch-zos` for the OS linkage of MVS and z/OS, `s370-arena`,
`s370xa-arena`, `s390-arena`, `zarch-arena` for ANVIL's arena linkage, which the plain names keep), `-print-arch`
(print the target's `-arch=` name and exit), `-mcpu=` (a CPU model of that target; without it
ANVIL's default for the target, `pentium4` on `x86` as clang `-m32`), `-O0` to `-O3`, `-fixed` and `-free`
(the source format; by default chosen per file, see MAPPING.md, "Source format"), `-I dir` (a directory COPY
searches), `-no-main` (no `main`: the programs are only called), `-fdebugging-line` (compile the debugging
lines), `-g` (DWARF debug information: each program as a function and each paragraph and statement at its
line, in the source or its copybook, so a debugger breaks and steps by COBOL line; the data items are not
described), `-print-spool=file` and `-print-command=cmd`
(where PRINTER output goes, and the command run on it when it closes; `/tmp/cobol.prn` and `lpr -h`
by default, on Windows `cobol.prn` and none; an empty command keeps the spool),
`-screen=vt|console|dump|stream|auto` (the screen's driver; auto, the default, takes the Windows
console or the terminal when there is one), `-compile-time=YYYYMMDDHHMMSS` (the compilation time, in
UTC, that WHEN-COMPILED returns, years 1601 to 9999, for a reproducible build; by default the time of
the compilation), and `-dump-ir` (the ANVIL IR on standard error).

The first program of a source file is the main program unless `-no-main` is given; every outermost
program of the file is an external function named after its PROGRAM-ID (lowercase, other characters
than letters and digits as `_`: `SUB-PROG` is `sub_prog`), which C code can call too.

For another target, build coblib for it as `tests/run_tests.sh` does (see RUNTIME.md,
"Building"): with the target's C library (`coblib/os_posix.c`), or with `coblib/os_windows.c` and
MinGW-w64 for Windows.

## Layout

| Path | Contents |
|------|----------|
| `src/source.c`, `src/lexer.c` | the source reader (formats, continuation, comments) and the lexer with COPY and REPLACE |
| `src/parse.c`, `src/parse_data.c`, `src/parse_expr.c`, `src/parse_proc.c`, `src/parser.h` | the parser: program structure and the environment division, the data division, identifiers, expressions and conditions, the procedure division |
| `src/cobcy.h` | the syntax tree and the interfaces between the parts |
| `src/picture.c`, `src/layout.c` | pictures; names, record layout and initial images |
| `src/host.c` | the operating-system services the compiler's copy of coblib's data routines needs |
| `src/cg.c`, `src/runtime.c`, `src/codegen.h` | the ANVIL module, constants and temporaries; coblib's entry points as ANVIL declarations |
| `src/cg_data.c` | storage, addresses, subscripts, reference modification, operands and fields |
| `src/cg_arith.c`, `src/cg_cond.c` | arithmetic and the arithmetic statements; conditions |
| `src/cg_stmt.c`, `src/cg_proc.c`, `src/cg_file.c` | the statements; programs, PERFORM, GO TO, ALTER, CALL, CANCEL; files and sorting |
| `src/cg_screen.c` | the SCREEN SECTION, DISPLAY and ACCEPT of screens and the screen's clauses |
| `src/main.c`, `src/util.c` | options and the driver; memory and diagnostics |
| `coblib/` | the run-time library |
| `tests/exec/` | the execution corpus: one directory per test |
| `tests/unit/` | coblib unit checks (`numeric_test.c`, `file_test.c`, `strings_test.c`, `rdd_test.c` for the tables and indexes, `term_test.c` for the screen, `os_test.c` for the operating-system layer) |
| `tests/unsupported/` | programs the compiler must reject |
| `tests/run_tests.sh` | builds and runs the corpus for one target |
| `tests/known_failures` | runs that fail because of open ANVIL defects |

## Tests

Each directory of `tests/exec` holds one or more programs, run in name order in one fresh
directory (with a copy of `input/`), the expected transcript (`expected`: standard output and
error, and `[exit N]` after each program) and the files they must leave (`files/`, compared byte
for byte, so they also check that binary and packed data are the same on every target). Optional
`<program>.stdin` files feed ACCEPT (and the screen's keys), `<program>.flags` gives the compiler
more options (`-screen=dump`), `<program>.hfp` lists the images (in hexadecimal) of COMP-1 and COMP-2 VALUE
clauses the program's records must hold on the targets of hexadecimal floating point (s390, s370, s370_xa),
`expected.<arch>` replaces `expected` where a target's system differs, `helper.c` holds C functions a CALL test calls,
`modules/*.cob` are programs compiled separately with `-no-main` and linked into every program of
the test, and `*.cpy` files are copybooks. The expected outputs of the programs inherited from the
C-generating version (`test00` to `test13`, `prog14` to `prog428`) were that version's outputs and
follow COBOL where it departed from it (MAPPING.md, "Differences from the C-generating version");
the other tests check behaviour derived from the standard. `tests/unsupported` holds programs that
must be rejected, each with the diagnostic its `* expect:` line names.

`tests/run_tests.sh [--arch=ARCH] [--opt=-O2 | --all-opts] [--sysroot=DIR] [--debug] [test ...]` compiles
each program for the target (by default cobcy's, `cobcy -print-arch`, which must be the host's of
`tests/host_arch.sh`; without one it prints that the host corpus is skipped), links it with coblib built
for the target and runs it: on the host for the host's target, and for i386 on an x86-64 host (on another
host x86-64 and i386 are compiled and assembled only), under Wine for Windows x64 (built with MinGW-w64),
under qemu-user for the others of ARM64, PowerPC and m68k (static programs with the C library of `--sysroot`,
the root of a Linux system for the architecture; without it they are compiled and assembled only), and not at all for
the mainframe targets, whose HLASM cannot be assembled here (their programs are compiled, and
with an s390x `--sysroot` the coblib checks run on s390x Linux under qemu for zarch).
`--debug` builds every program with `-g` as well: the runs use that build, whose text must carry
line rows and, without its debug information (`tests/strip_debug.c` at the root), equal the text
built without `-g`. Every compile of the harness takes one `-compile-time=`, so a program that reads
WHEN-COMPILED compiles to the same text both ways; on each target the harness also checks that two
compiles with one time are byte-identical, that another time changes the text, that a compile without
`-compile-time=` takes the clock's time and that malformed times are refused (`when_compiled` checks
the value a program reads).

At every optimization level the corpus passes on x86-64, i386, Windows x64, ARM64, ppc32, ppc64,
ppc64le, m68k and compiles for zarch, s390, s370 and s370_xa. `tests/known_failures` lists the runs open ANVIL
defects make fail (none now; see MAPPING.md, "ANVIL limitations met").

The NIST COBOL-85 test suite (CCVS85, `newcob.val`) is not part of the repository; MAPPING.md,
"Conformance", gives the results of its modules on x86-64 at the last check.
