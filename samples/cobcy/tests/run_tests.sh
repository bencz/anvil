#!/usr/bin/env bash
# Execution tests of cobcy: every directory under tests/exec is one test,
# its programs (*.cob, in name order) compiled through ANVIL for the chosen
# target, linked with coblib built for that target and run one after the
# other in a fresh directory holding a copy of input/.  The transcript of
# the runs (standard output and error, then "[exit N]" for each program) must
# equal `expected` (`expected.<arch>` where a target's system differs: a
# device Windows does not have), and each file under files/ the file of that name the
# programs left behind.  <program>.stdin, when present, is the program's
# standard input, and <program>.flags more options for the compiler (the
# screen's -screen=dump); helper.c, when present, is compiled for the target and
# linked into every program of the test (CALL targets), and so is every
# program of modules/*.cob, compiled separately with -no-main.
#
# The host's target (tests/host_arch.sh, the default --arch) runs on the host
# with the C library (a host cobcy has no target for, macOS or Linux s390x,
# skips the corpus, saying so), and so does x86 (-m32) on an x86-64 host; on another
# host x86_64 and x86 are compiled and assembled only.  x86_64_windows
# is built with MinGW-w64 (coblib with coblib/os_windows.c) and runs under
# Wine (skipped where either is missing).  The others of arm64, ppc32, ppc64,
# ppc64le and m68k are linked statically with the target's C library from --sysroot=DIR
# (the root of a Linux system for that architecture: DIR/usr/<triple>/lib
# or DIR/usr/lib) and run under qemu-user; without --sysroot their
# programs are compiled and assembled only.  m68k builds with GCC
# (m68k-linux-gnu-gcc: clang has no m68k target), its C library and libgcc
# from a Debian-style sysroot (DIR/usr/m68k-linux-gnu,
# DIR/usr/lib/gcc-cross/m68k-linux-gnu/<version>).  The IBM mainframe targets
# (zarch, s390, s370, s370_xa) emit HLASM, which cannot be assembled or run
# here: their programs are only compiled.  Every target that runs also runs
# the coblib unit checks (tests/unit/*_test.c) and the fatal-signal check
# (tests/unit/fatal_signal.c); zarch runs them on s390x Linux under
# qemu-user when given an s390x --sysroot, as a big-endian 64-bit check of
# the library.
# With the host target, the programs under tests/unsupported must be
# rejected with the diagnostic their "* expect:" line names.  tests/known_failures lists the runs that fail
# because of open ANVIL defects: they report XFAIL, and XPASS (a failure)
# once they pass, so the list stays current.
# --debug compiles every program and module with -g as well: the runs use the
# -g build, whose text carries line rows and, its debug information removed
# (tests/strip_debug.c, built with the host cc), equals the text compiled
# without -g.  Every compile takes one compilation time (-compile-time=, which
# a test's <program>.flags may replace), so WHEN-COMPILED is the same in both;
# on each target two compiles with one time must be byte-identical, another
# time must change the text, and a time that names no day must be refused.
#
# Usage: tests/run_tests.sh [--arch=ARCH] [--cpu=NAME] [--opt=-O0|-O1|-O2|-O3] [--all-opts] [--cc=clang] [--sysroot=DIR] [--debug] [test ...]
set -u

SAMPLE="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="$(cd "$SAMPLE/../.." && pwd)"
COBCY="$SAMPLE/cobcy"
source "$ROOT/tests/host_arch.sh"
ARCH=""
ARCH_GIVEN=0
CPU_FLAGS=()
OPTS=(-O0)
CC=clang
SYSROOT=""
DEBUG=0
TESTS=()
for arg in "$@"; do
    case "$arg" in
        --arch=*) ARCH="${arg#--arch=}"; ARCH_GIVEN=1 ;;
        --cpu=*) CPU_FLAGS=(-mcpu="${arg#--cpu=}") ;;
        --opt=*) OPTS=("${arg#--opt=}") ;;
        --all-opts) OPTS=(-O0 -O1 -O2 -O3) ;;
        --cc=*) CC="${arg#--cc=}" ;;
        --sysroot=*) SYSROOT="${arg#--sysroot=}" ;;
        --debug) DEBUG=1 ;;
        -h|--help) sed -n '2,/^# Usage/p' "$0"; exit 0 ;;
        *) TESTS+=("$arg") ;;
    esac
done
if [ ! -x "$COBCY" ]; then
    echo "$COBCY is not built (make -C samples/cobcy)" >&2
    exit 2
fi
# cobcy's default target, the host's when cobcy has a form for its programs;
# --arch chooses another.
COBCY_DEFAULT=$("$COBCY" -print-arch 2> /dev/null) || COBCY_DEFAULT=""
if [ -n "$COBCY_DEFAULT" ] && [ "$COBCY_DEFAULT" != "$host_arch" ]; then
    echo "cobcy's default target ($COBCY_DEFAULT) is not the host's (${host_arch:-none}, tests/host_arch.sh)" >&2
    exit 1
fi
# The names of samples/cobcy/src/main.c's architectures[].
COBCY_NAMES=" x86_64 x86_64_windows x86 arm64 ppc32 ppc64 ppc64le m68k s370 s370_xa s390 zarch "
for name in $COBCY_NAMES; do
    if [ "$("$COBCY" -arch="$name" -print-arch 2> /dev/null)" != "$name" ]; then
        echo "cobcy -arch=$name -print-arch: not $name" >&2
        exit 1
    fi
done
if [ "$ARCH_GIVEN" = 0 ]; then
    if [ -n "$COBCY_DEFAULT" ]; then
        ARCH="$COBCY_DEFAULT"
    elif [ -n "$host_arch" ] && [[ "$COBCY_NAMES" == *" $host_arch "* ]]; then
        echo "cobcy has no default target, but the host's is $host_arch (tests/host_arch.sh)" >&2
        exit 1
    else
        echo "cobcy has no target for this host (${host_arch:-none}): the host corpus is skipped; --arch names another target"
        exit 0
    fi
fi
DEBUG_FLAGS=()
[ "$DEBUG" = 1 ] && DEBUG_FLAGS=(-g)
COMPILE_TIME_FLAGS=(-compile-time=20261223120000)

# MODE: how programs are built and run (host, qemu, wine, assemble only or
# compile only); RUNTIME: how coblib and its unit checks run (host, qemu,
# wine or none).  TARGET_CC: the C compiler and assembler for the target;
# LINK_FLAGS: its options to link a static program against --sysroot's C
# library (ppc64's ELFv1 objects need the GNU linker); LINK_LIBS: libraries
# named after every object.
# HEX_FLOAT: the target has hexadecimal floating point only: the COMP-1 and
# COMP-2 values a program's <program>.hfp lists (one hexadecimal image a
# line) must be among the bytes of its records' initial images.
MODE=host
HEX_FLOAT=0
TARGET_CFLAGS=()
QEMU=""
LINK_FLAGS=()
LINK_LIBS=()
TARGET_CC=""
case "$ARCH" in
    x86_64) ;;
    x86_64_windows) MODE=wine; TARGET_CC=x86_64-w64-mingw32-gcc ;;
    x86) TARGET_CFLAGS=(-m32) ;;
    arm64) MODE=qemu; TARGET_CFLAGS=(--target=aarch64-linux-gnu); QEMU=qemu-aarch64-static; LINK_FLAGS=(-fuse-ld=lld) ;;
    ppc32) MODE=qemu; TARGET_CFLAGS=(--target=powerpc-linux-gnu); QEMU=qemu-ppc-static; LINK_FLAGS=(-fuse-ld=lld) ;;
    ppc64) MODE=qemu; TARGET_CFLAGS=(--target=powerpc64-linux-gnu -mabi=elfv1); QEMU=qemu-ppc64-static
           LINK_FLAGS=(--ld-path="$(command -v powerpc64-linux-gnu-ld)") ;;
    ppc64le) MODE=qemu; TARGET_CFLAGS=(--target=powerpc64le-linux-gnu); QEMU=qemu-ppc64le-static; LINK_FLAGS=(-fuse-ld=lld) ;;
    m68k) MODE=qemu; TARGET_CC=m68k-linux-gnu-gcc; QEMU=qemu-m68k-static ;;
    zarch) MODE=compile; TARGET_CFLAGS=(--target=s390x-linux-gnu); QEMU=qemu-s390x-static; LINK_FLAGS=(-fuse-ld=lld) ;;
    s390|s370|s370_xa) MODE=compile; HEX_FLOAT=1 ;;
    "") echo "--arch names no target" >&2; exit 2 ;;
    *) echo "unknown --arch=$ARCH" >&2; exit 2 ;;
esac
# What the host runs (tests/host_arch.sh, host_runs) runs on the host with
# the native compiler; x86 and x86-64 have no emulated form here.
if { [ "$MODE" = qemu ] || [ "$MODE" = host ]; } && RUN_CFLAGS=$(host_runs "$ARCH"); then
    # cobcy's code has ANVIL's default relocation model, static on the ELF targets.
    MODE=host; read -r -a TARGET_CFLAGS <<< "$RUN_CFLAGS"; QEMU=""; TARGET_CC=""
    read -r -a LINK_FLAGS <<< "$(static_link_flags "$ARCH")"
elif [ "$MODE" = host ]; then
    MODE=assemble
    case "$ARCH" in
        x86_64) TARGET_CFLAGS=(--target=x86_64-linux-gnu) ;;
        x86) TARGET_CFLAGS=(--target=i386-linux-gnu) ;;
    esac
fi
RUNTIME=$MODE
[ "$MODE" = compile ] || [ "$MODE" = assemble ] && RUNTIME=none
if [ -n "$QEMU" ]; then
    if [ -n "$SYSROOT" ] && [ "$ARCH" = ppc64 ] && ! command -v powerpc64-linux-gnu-ld > /dev/null 2>&1; then
        echo "ppc64: powerpc64-linux-gnu-ld (GNU binutils) is needed to link ELFv1 programs" >&2
        exit 2
    fi
    if [ -n "$SYSROOT" ]; then
        RUNTIME=qemu
        TARGET_CFLAGS+=(--sysroot="$SYSROOT")
        LINK_FLAGS+=(-static)
        if [ "$ARCH" = m68k ]; then
            triple=m68k-linux-gnu
            TARGET_CFLAGS+=(-isystem "$SYSROOT/usr/$triple/include" -B"$SYSROOT/usr/$triple/lib" -L"$SYSROOT/usr/$triple/lib")
            for libgcc_dir in "$SYSROOT/usr/lib/gcc-cross/$triple"/*; do
                [ -d "$libgcc_dir" ] && TARGET_CFLAGS+=(-L"$libgcc_dir")
            done
            # A cross GCC built without a C library links libgcc alone; glibc's own unwinding calls need libgcc_eh.
            LINK_LIBS=(-Wl,--start-group -lc -lgcc -lgcc_eh -Wl,--end-group)
        fi
    elif [ "$MODE" = qemu ]; then
        MODE=assemble
        RUNTIME=none
    fi
fi
[ -n "$TARGET_CC" ] || TARGET_CC=$CC
if [ "$MODE" = wine ]; then
    if ! command -v "$TARGET_CC" > /dev/null 2>&1 || ! command -v wine > /dev/null 2>&1; then
        echo "$ARCH: skipped (MinGW-w64 or Wine unavailable)"
        exit 0
    fi
    # Wine without a display: no window system's driver loads (nor writes to the standard error).  Its first start
    # in a session sets the session up, and what that writes is not a program's.
    export WINEDEBUG=-all WINEDLLOVERRIDES="winex11.drv,winewayland.drv=d"
    wine cmd.exe /c exit > /dev/null 2>&1
fi

OUT="$SAMPLE/tests/output/$ARCH"
rm -rf "$OUT"
mkdir -p "$OUT/coblib"
STRIP_DEBUG="$OUT/strip_debug"
if [ "$DEBUG" = 1 ] && ! cc -std=c11 -O2 -I"$ROOT/tests" "$ROOT/tests/strip_debug.c" -o "$STRIP_DEBUG"; then
    echo "$ARCH: cannot build tests/strip_debug.c"
    exit 1
fi
failures=0
passes=0

fail() {
    echo "FAIL $1"
    failures=$((failures + 1))
}

# "arch opt test reason" lines; '*' matches any architecture.
is_known_failure() {
    local name=$1 opt=$2
    awk -v arch="$ARCH" -v opt="$opt" -v name="$name" \
        '$1 !~ /^#/ && ($1 == arch || $1 == "*") && $2 == opt && $3 == name { found = 1 } END { exit !found }' \
        "$SAMPLE/tests/known_failures"
}

# coblib for the target: on Windows (os_windows.c) or POSIX (os_posix.c).
COBLIB_OBJECTS=()
build_coblib() {
    local sources
    read -r -a sources <<< "$(make -s --no-print-directory -C "$SAMPLE" coblib-names)"
    local flags=(-std=c11 -O2 -Wall -Wextra)
    if [ "$RUNTIME" = wine ]; then
        sources+=(os_windows)
    else
        sources+=(os_posix)
        flags+=(-D_POSIX_C_SOURCE=200809L)
    fi
    for source in "${sources[@]}"; do
        "$TARGET_CC" "${TARGET_CFLAGS[@]}" "${flags[@]}" -c "$SAMPLE/coblib/$source.c" -o "$OUT/coblib/$source.o" || return 1
        COBLIB_OBJECTS+=("$OUT/coblib/$source.o")
    done
    # ANVIL's decimal routines (the decimal operations the compiler emits call them).
    "$TARGET_CC" "${TARGET_CFLAGS[@]}" "${flags[@]}" -c "$ROOT/runtime/anvil_decimal.c" -o "$OUT/coblib/anvil_decimal.o" || return 1
    COBLIB_OBJECTS+=("$OUT/coblib/anvil_decimal.o")
}

# With --debug, recompiles $1 (the -g text) without -g into $1.plain (the
# compiler's arguments follow) and checks the -g text: true when it carries
# line rows and, its debug information removed, equals the plain text.
debug_neutral() {
    local debug_text=$1
    shift
    [ "$DEBUG" = 1 ] || return 0
    "$COBCY" "${COMPILE_TIME_FLAGS[@]}" "$@" -o "$debug_text.plain" > /dev/null 2>&1 || return 1
    # The mainframe targets print no debug information.
    if [ "$MODE" != compile ] && ! grep -q '^	\.loc ' "$debug_text"; then
        return 1
    fi
    "$STRIP_DEBUG" "$debug_text" | cmp -s - "$debug_text.plain"
}

# Links objects into $1 for the target ($1.exe for Windows: MinGW adds the suffix).
link_program() {
    local binary=$1
    shift
    "$TARGET_CC" "${TARGET_CFLAGS[@]}" ${LINK_FLAGS[@]+"${LINK_FLAGS[@]}"} -o "$binary" "$@" "${COBLIB_OBJECTS[@]}" \
        ${LINK_LIBS[@]+"${LINK_LIBS[@]}"}
}

# Seconds a program may run: a COBOL test's, and a coblib unit check's (whole
# files written and read through every organization, slow under qemu-user).
PROGRAM_SECONDS=20
UNIT_CHECK_SECONDS=120
RUN_SECONDS=$PROGRAM_SECONDS

run_program() {
    if [ "$RUNTIME" = qemu ]; then
        timeout "$RUN_SECONDS" "$QEMU" "$@"
    elif [ "$RUNTIME" = wine ]; then
        local program=$1
        shift
        timeout "$RUN_SECONDS" wine "$program.exe" "$@"
    else
        timeout "$RUN_SECONDS" "$@"
    fi
}

# tests/unit/fatal_signal.c, ended with SIGTERM from outside once it waits
# (on an empty pipe that stays open): its handler must have run and the
# signal ended it.
check_fatal_signal() {
    local program="$OUT/fatal_signal"
    "$TARGET_CC" "${TARGET_CFLAGS[@]}" -std=c11 -O2 -Wall -Wextra -c \
        "$SAMPLE/tests/unit/fatal_signal.c" -o "$program.o" && link_program "$program" "$program.o" || return 1
    local fifo="$OUT/fatal_signal.fifo"
    rm -f "$fifo"
    mkfifo "$fifo" || return 1
    exec {pipe}<> "$fifo"
    local runner=()
    [ "$RUNTIME" = qemu ] && runner=("$QEMU")
    (cd "$OUT" && exec "${runner[@]}" "$program") < "$fifo" > "$program.log" 2>&1 &
    local pid=$! tries=0
    while ! grep -q waiting "$program.log" 2>/dev/null && [ $tries -lt 200 ]; do
        sleep 0.1
        tries=$((tries + 1))
    done
    kill -TERM "$pid" 2>/dev/null
    wait "$pid"
    local status=$?
    exec {pipe}>&-
    rm -f "$fifo"
    [ "$status" -eq $((128 + 15)) ] && grep -q "handler ran" "$program.log"
}

if [ "$RUNTIME" != none ]; then
    if ! build_coblib; then
        echo "FAIL building coblib for $ARCH"
        exit 1
    fi
    for unit_source in "$SAMPLE"/tests/unit/*_test.c; do
        unit="$OUT/$(basename "$unit_source" .c)"
        if "$TARGET_CC" "${TARGET_CFLAGS[@]}" -std=c11 -O2 -Wall -Wextra -c \
                "$unit_source" -o "$unit.o" && link_program "$unit" "$unit.o" &&
           (cd "$OUT" && RUN_SECONDS=$UNIT_CHECK_SECONDS && run_program "$unit" > "$unit.log" 2>&1); then
            passes=$((passes + 1))
        else
            fail "coblib unit checks $(basename "$unit") ($ARCH): $(tail -3 "$unit.log" 2>/dev/null | tr '\n' ' ')"
        fi
    done
    # Wine turns no signal sent to it from outside into the console's events.
    if [ "$RUNTIME" = wine ]; then
        :
    elif ! check_fatal_signal; then
        fail "fatal-signal handler ($ARCH): $(tr '\n' ' ' < "$OUT/fatal_signal.log" 2>/dev/null)"
    else
        passes=$((passes + 1))
    fi
fi

run_test() {
    local dir=$1 opt=$2
    local name
    name=$(basename "$dir")
    local work="$OUT/$name$opt"
    local run="$work/run"
    mkdir -p "$run"
    [ -d "$dir/input" ] && cp -r "$dir/input/." "$run/"
    local helper=()
    if [ -f "$dir/helper.c" ] && [ "$MODE" != compile ] && [ "$MODE" != assemble ]; then
        if ! "$TARGET_CC" "${TARGET_CFLAGS[@]}" -std=c11 -O1 -Wall -Wextra -I"$SAMPLE/coblib" \
                -c "$dir/helper.c" -o "$work/helper.o"; then
            fail "$name $opt: helper.c does not compile"
            return
        fi
        helper=("$work/helper.o")
    fi
    local module
    for module in "$dir"/modules/*.cob; do
        [ -f "$module" ] || continue
        local module_name
        module_name=$(basename "$module" .cob)
        if ! "$COBCY" -arch="$ARCH" "${CPU_FLAGS[@]}" "$opt" "${DEBUG_FLAGS[@]}" "${COMPILE_TIME_FLAGS[@]}" -no-main -o "$work/module_$module_name.s" "$module" \
                > "$work/module_$module_name.log" 2>&1; then
            fail "$name $opt: cobcy failed on module $module_name: $(head -3 "$work/module_$module_name.log" | tr '\n' ' ')"
            return
        fi
        if ! debug_neutral "$work/module_$module_name.s" -arch="$ARCH" "${CPU_FLAGS[@]}" "$opt" -no-main "$module"; then
            fail "$name $opt: -g changes the code of module $module_name"
            return
        fi
        [ "$MODE" = compile ] && continue
        if ! "$TARGET_CC" "${TARGET_CFLAGS[@]}" -c "$work/module_$module_name.s" -o "$work/module_$module_name.o" 2> "$work/module_$module_name.as.log"; then
            fail "$name $opt: module $module_name does not assemble"
            return
        fi
        helper+=("$work/module_$module_name.o")
    done
    : > "$work/transcript"
    local cob
    for cob in "$dir"/*.cob; do
        local program
        program=$(basename "$cob" .cob)
        # <program>.flags: more options for the compiler (-screen=dump).
        local flags=()
        [ -f "$dir/$program.flags" ] && read -r -a flags < "$dir/$program.flags"
        if ! "$COBCY" -arch="$ARCH" "${CPU_FLAGS[@]}" "$opt" "${DEBUG_FLAGS[@]}" "${COMPILE_TIME_FLAGS[@]}" "${flags[@]}" \
                -print-spool=printer.out -print-command= -o "$work/$program.s" "$cob" \
                > "$work/$program.log" 2>&1; then
            fail "$name $opt: cobcy failed on $program: $(head -3 "$work/$program.log" | tr '\n' ' ')"
            return
        fi
        if ! debug_neutral "$work/$program.s" -arch="$ARCH" "${CPU_FLAGS[@]}" "$opt" "${flags[@]}" -print-spool=printer.out -print-command= "$cob"; then
            fail "$name $opt: -g changes the code of $program"
            return
        fi
        if [ "$MODE" = assemble ]; then
            if ! "$TARGET_CC" "${TARGET_CFLAGS[@]}" -c "$work/$program.s" -o "$work/$program.o" 2> "$work/$program.as.log"; then
                fail "$name $opt: $program does not assemble: $(head -3 "$work/$program.as.log" | tr '\n' ' ')"
                return
            fi
            continue
        fi
        if [ "$MODE" = compile ]; then
            if [ ! -s "$work/$program.s" ]; then
                fail "$name $opt: no output for $program"
                return
            fi
            if [ "$HEX_FLOAT" = 1 ] && [ -f "$dir/$program.hfp" ]; then
                # The HLASM images are one DC X'hh' a byte.
                local image image_value
                image=$(sed -n "s/^ *DC    X'\([0-9A-F][0-9A-F]\)'\$/\1/p" "$work/$program.s" | tr -d '\n')
                while read -r image_value; do
                    if [ -n "$image_value" ] && [[ "$image" != *"$image_value"* ]]; then
                        fail "$name $opt: $program has no initial value $image_value in hexadecimal floating point"
                        return
                    fi
                done < "$dir/$program.hfp"
            fi
            continue
        fi
        if ! "$TARGET_CC" "${TARGET_CFLAGS[@]}" -c "$work/$program.s" -o "$work/$program.o" 2> "$work/$program.as.log" ||
           ! link_program "$work/$program" "$work/$program.o" "${helper[@]}" 2> "$work/$program.ld.log"; then
            fail "$name $opt: $program does not assemble or link: $(head -3 "$work/$program".*.log | tr '\n' ' ')"
            return
        fi
        local stdin=/dev/null
        [ -f "$dir/$program.stdin" ] && stdin="$dir/$program.stdin"
        (cd "$run" && run_program "$work/$program" < "$stdin" >> "$work/transcript" 2>&1
         echo "[exit $?]" >> "$work/transcript")
    done
    if [ "$MODE" != compile ] && [ "$MODE" != assemble ]; then
        local expected="$dir/expected"
        [ -f "$dir/expected.$ARCH" ] && expected="$dir/expected.$ARCH"
        if ! diff -u "$expected" "$work/transcript" > "$work/transcript.diff"; then
            fail "$name $opt: output differs (see $work/transcript.diff)"
            return
        fi
        local expected_file
        for expected_file in "$dir"/files/*; do
            [ -f "$expected_file" ] || continue
            if ! diff -u "$expected_file" "$run/$(basename "$expected_file")" > "$work/files.diff"; then
                fail "$name $opt: file $(basename "$expected_file") differs (see $work/files.diff)"
                return
            fi
        done
    fi
    passes=$((passes + 1))
    rm -rf "$work"
}

if [ ${#TESTS[@]} -eq 0 ]; then
    for dir in "$SAMPLE"/tests/exec/*/; do
        TESTS+=("$(basename "$dir")")
    done
fi
for opt in "${OPTS[@]}"; do
    for name in "${TESTS[@]}"; do
        if is_known_failure "$name" "$opt"; then
            before=$failures
            run_test "$SAMPLE/tests/exec/$name" "$opt" > /dev/null
            if [ $failures -gt $before ]; then
                failures=$before
                echo "XFAIL $name $opt ($ARCH)"
            elif [ "$MODE" = compile ] || [ "$MODE" = assemble ]; then
                # Not run here: a failure at run time cannot show.
                :
            else
                passes=$((passes - 1))
                fail "XPASS $name $opt: remove it from tests/known_failures"
            fi
        else
            run_test "$SAMPLE/tests/exec/$name" "$opt"
        fi
    done
done

# Two compiles of a program that reads WHEN-COMPILED: byte-identical with one
# compilation time, different with another; a compile without a time takes
# the clock's (UTC, read before and after it); malformed times are refused.
# Prints what fails.
reproducible_compile() {
    local cob="$SAMPLE/tests/exec/when_compiled/when_compiled.cob" text="$OUT/compile_time"
    local flags=(-arch="$ARCH" "${CPU_FLAGS[@]}" "${OPTS[0]}" "${DEBUG_FLAGS[@]}")
    if ! "$COBCY" "${flags[@]}" "${COMPILE_TIME_FLAGS[@]}" -o "$text.first.s" "$cob" > /dev/null 2>&1 ||
       ! "$COBCY" "${flags[@]}" "${COMPILE_TIME_FLAGS[@]}" -o "$text.second.s" "$cob" > /dev/null 2>&1 ||
       ! "$COBCY" "${flags[@]}" -compile-time=20251223120000 -o "$text.other.s" "$cob" > /dev/null 2>&1; then
        echo "a compile fails"
    elif ! cmp -s "$text.first.s" "$text.second.s"; then
        echo "two compiles with one -compile-time= differ"
    elif cmp -s "$text.first.s" "$text.other.s"; then
        echo "another -compile-time= changes nothing"
    else
        local before after second taken=0
        before=$(date -u +%s)
        if ! "$COBCY" "${flags[@]}" -o "$text.clock.s" "$cob" > /dev/null 2>&1; then
            echo "a compile without -compile-time= fails"
            return
        fi
        after=$(date -u +%s)
        for second in $(seq "$before" "$after"); do
            "$COBCY" "${flags[@]}" -compile-time="$(date -u -d "@$second" +%Y%m%d%H%M%S)" -o "$text.second.s" "$cob" > /dev/null 2>&1 &&
                cmp -s "$text.clock.s" "$text.second.s" && taken=1
        done
        if [ "$taken" = 0 ]; then
            echo "a compile without -compile-time= does not take the clock's time"
            return
        fi
        # A 30th of February, a 29th in 2100, year 1600, hour 24, minute 60,
        # second 60, 13 and 15 digits, a letter and no time at all.
        local invalid
        for invalid in 20260230120000 21000229120000 16001231120000 20261223240000 20261223126000 20261223120060 \
                       2026122312000 202612231200000 2026122312000x ""; do
            if "$COBCY" "${flags[@]}" -compile-time="$invalid" -o "$text.invalid.s" "$cob" > /dev/null 2>&1; then
                echo "-compile-time=$invalid is taken"
                return
            fi
        done
    fi
}
compile_time_failure=$(reproducible_compile)
if [ -z "$compile_time_failure" ]; then
    passes=$((passes + 1))
else
    fail "compile-time: $compile_time_failure"
fi

if [ -n "$ARCH" ] && [ "$ARCH" = "$COBCY_DEFAULT" ]; then
    for cob in "$SAMPLE"/tests/unsupported/*.cob; do
        name=$(basename "$cob" .cob)
        "$COBCY" -o "$OUT/$name.s" "$cob" > "$OUT/$name.log" 2>&1
        status=$?
        expected=$(sed -n 's/^ *\* expect: \(.*\)$/\1/p' "$cob" | tr -d '\r' | head -n 1)
        if [ -z "$expected" ]; then
            fail "unsupported/$name: no '* expect:' line names its diagnostic"
        elif [ $status -eq 1 ] && grep -qF "error: $expected" "$OUT/$name.log"; then
            passes=$((passes + 1))
        else
            fail "unsupported/$name: expected exit status 1 and the error '$expected', got $status"
        fi
    done
fi

[ "$MODE" = assemble ] && echo "$ARCH: compiled and assembled only (no --sysroot, or no host that runs it)"
echo "$ARCH: $passes passed, $failures failed"
[ $failures -eq 0 ]
