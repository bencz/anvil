# cobcy

cobcy is a COBOL compiler built on ANVIL. It parses a COBOL program, builds ANVIL IR for it with
the public API and lets ANVIL emit assembly for any ANVIL target; the program then links with
coblib, cobcy's run-time library. It started as Mike Sharov's 1996 COBOL-to-C compiler (MIT
license, see `LICENSE`), whose grammar and run-time semantics it keeps.

The supported language is a subset of ANSI COBOL: the four divisions, PICTURE items and group
items, VALUE, the console and sequential, line sequential, relative and indexed files, MOVE, ADD,
SUBTRACT, MULTIPLY, DIVIDE (with ROUNDED and ON SIZE ERROR), COMPUTE (with ROUNDED), IF/ELSIF/ELSE, GO TO,
PERFORM (TIMES, VARYING ... AFTER, UNTIL), INITIALIZE, ACCEPT (also FROM DATE, DAY, DAY-OF-WEEK and
TIME), DISPLAY, CALL and STOP RUN. [docs/MAPPING.md](docs/MAPPING.md) maps each construct to the
IR and the run-time routines and lists what is not supported; [docs/RUNTIME.md](docs/RUNTIME.md)
describes coblib.

## Building

Requires a C11 compiler, bison and flex. From this directory:

```sh
make            # ./cobcy and build/libcob.a (coblib for the host); builds libanvil first
make test       # coblib unit checks and the execution corpus on the host
make test-cross # the corpus on i386, ARM64, ppc32, ppc64 and ppc64le (qemu-user) and the mainframe targets
make test-all   # both
make clean
```

From the repository root, `make cobcy`, `make test-cobcy` and `make test-cobcy-cross` do the same.

## Using it

```sh
./cobcy -o hello.s hello.cob                       # assembly for the host
cc -o hello hello.s build/libcob.a && ./hello
./cobcy -arch=ppc64 -O2 -o hello.s hello.cob       # another target
./cobcy -arch=zarch -o hello.asm hello.cob         # HLASM for z/Architecture
```

Options: `-o file`, `-arch=` (`x86_64`, `x86`, `arm64`, `ppc32`, `ppc64`, `ppc64le`, `s370`,
`s370_xa`, `s390`, `zarch`; the host by default), `-mcpu=` (a CPU model of that target), `-O0` to
`-O3`, `-print-spool=file` and `-print-command=cmd` (where PRINTER output goes, and the command
run on it when it closes; `/tmp/cobol.prn` and `lpr -h` by default, an empty command keeps the
spool), and `-dump-ir` (the ANVIL IR on standard error).

For a target the host cannot link for, build coblib for it as `tests/run_tests.sh` does (see
RUNTIME.md, "Building"): freestanding with `coblib/os_linux.c` for Linux targets without a C
library.

## Layout

| Path | Contents |
|------|----------|
| `src/scanner.l`, `src/parser.y` | the scanner and the grammar |
| `src/main.c` | options and the driver |
| `src/util.c` | diagnostics, memory, the token stack the grammar's actions share |
| `src/picture.c`, `src/symbol.c` | pictures and the symbol table |
| `src/codegen.c`, `src/runtime.c` | the ANVIL module, functions and constants; coblib's entry points as ANVIL declarations |
| `src/data.c` | the data division: storage types, globals and VALUE |
| `src/value.c` | operands, conversions, MOVE, numeric rounding and division, item I/O |
| `src/statement.c` | ACCEPT, DISPLAY, MOVE, arithmetic, COMPUTE, INITIALIZE |
| `src/procedure.c` | paragraphs, the dispatcher, GO TO, PERFORM, IF, conditions, CALL, STOP RUN |
| `src/fileio.c` | SELECT, FD, special names, OPEN, CLOSE, READ, WRITE, REWRITE |
| `coblib/` | the run-time library |
| `tests/exec/` | the execution corpus: one directory per test |
| `tests/unit/coblib_test.c` | coblib unit checks |
| `tests/unsupported/` | programs the compiler must reject |
| `tests/run_tests.sh` | builds and runs the corpus for one target |
| `tests/known_failures` | runs that fail because of open ANVIL defects |

## Tests

Each directory of `tests/exec` holds one or more programs, run in name order in one fresh
directory (with a copy of `input/`), the expected transcript (`expected`: standard output and
error, and `[exit N]` after each program) and the files they must leave (`files/`). Optional
`<program>.stdin` files feed ACCEPT, and `helper.c` holds the C functions a CALL test calls. The
expected outputs of the programs inherited from the C-generating version (`test00` to `test13`,
`prog14` to `prog428`) were that version's outputs, built with the host C compiler, and follow
COBOL where it departed from it (numeric editing, MULTIPLY and DIVIDE, stores fitted to the
picture; MAPPING.md, "Differences from the C-generating version"); the other tests check behaviour
that version did not have. `tests/unsupported` holds programs that must be rejected, each with the
diagnostic its `* expect:` line names.

`tests/run_tests.sh [--arch=ARCH] [--opt=-O2 | --all-opts] [test ...]` compiles each program for
the target, links it with coblib built for the target and runs it: on the host for x86-64 and
i386, under qemu-user for ARM64 and PowerPC (static, freestanding programs), and not at all for
the mainframe targets, whose HLASM cannot be assembled here (their programs are compiled, and
the coblib checks run on s390x Linux under qemu for zarch).

At every optimization level the corpus passes on x86-64, i386, ARM64, ppc32, ppc64, ppc64le and
compiles for zarch, s390, s370 and s370_xa. `tests/known_failures` lists the runs open ANVIL
defects make fail (none now; see MAPPING.md, "ANVIL limitations met").
