#!/usr/bin/env bash
# Execution tests of cobcy: every directory under tests/exec is one test,
# its programs (*.cob, in name order) compiled through ANVIL for the chosen
# target, linked with coblib built for that target and run one after the
# other in a fresh directory holding a copy of input/.  The transcript of
# the runs (standard output and error, then "[exit N]" for each program) must
# equal `expected`, and each file under files/ the file of that name the
# programs left behind.  <program>.stdin, when present, is the program's
# standard input, and <program>.flags more options for the compiler (the
# screen's -screen=dump); helper.c, when present, is compiled for the target and
# linked into every program of the test (CALL targets), and so is every
# program of modules/*.cob, compiled separately with -no-main.
#
# x86_64 and x86 (-m32) run on the host with the C library.  arm64, ppc32,
# ppc64 and ppc64le run under qemu-user as static freestanding programs:
# coblib with its system-call layer (coblib/os_linux.c) and the C memory
# routines and compiler helpers of bench/ir/qemu.  The IBM mainframe
# targets (zarch, s390, s370, s370_xa) emit HLASM, which cannot be
# assembled or run here: their programs are only compiled.  Every target
# that runs also runs the coblib unit checks (tests/unit/*_test.c);
# zarch runs them on s390x Linux under qemu-user, as a big-endian 64-bit
# check of the library.
# With the host target, the programs under tests/unsupported must be
# rejected with the diagnostic their "* expect:" line names.  tests/known_failures lists the runs that fail
# because of open ANVIL defects: they report XFAIL, and XPASS (a failure)
# once they pass, so the list stays current.
#
# Usage: tests/run_tests.sh [--arch=ARCH] [--cpu=NAME] [--opt=-O0|-O1|-O2|-O3] [--all-opts] [--cc=clang] [test ...]
set -u

SAMPLE="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="$(cd "$SAMPLE/../.." && pwd)"
COBCY="$SAMPLE/cobcy"
ARCH=x86_64
CPU_FLAGS=()
OPTS=(-O0)
CC=clang
TESTS=()
for arg in "$@"; do
    case "$arg" in
        --arch=*) ARCH="${arg#--arch=}" ;;
        --cpu=*) CPU_FLAGS=(-mcpu="${arg#--cpu=}") ;;
        --opt=*) OPTS=("${arg#--opt=}") ;;
        --all-opts) OPTS=(-O0 -O1 -O2 -O3) ;;
        --cc=*) CC="${arg#--cc=}" ;;
        -h|--help) sed -n '2,27p' "$0"; exit 0 ;;
        *) TESTS+=("$arg") ;;
    esac
done

# MODE: how programs are built and run (host, qemu or compile only);
# RUNTIME: how coblib and its unit checks are (host, qemu or none).
# HEX_FLOAT: the target has hexadecimal floating point only, so a program
# with COMP-1 or COMP-2 items (marked by <program>.ieee) must be rejected.
MODE=host
HEX_FLOAT=0
TARGET_CFLAGS=()
QEMU=""
LINKER=""
case "$ARCH" in
    x86_64) ;;
    x86) TARGET_CFLAGS=(-m32) ;;
    arm64) MODE=qemu; TARGET_CFLAGS=(--target=aarch64-linux-gnu); QEMU=qemu-aarch64-static; LINKER=ld.lld ;;
    ppc32) MODE=qemu; TARGET_CFLAGS=(--target=powerpc-linux-gnu); QEMU=qemu-ppc-static; LINKER=ld.lld ;;
    ppc64) MODE=qemu; TARGET_CFLAGS=(--target=powerpc64-linux-gnu -mabi=elfv1); QEMU=qemu-ppc64-static; LINKER=powerpc64-linux-gnu-ld ;;
    ppc64le) MODE=qemu; TARGET_CFLAGS=(--target=powerpc64le-linux-gnu); QEMU=qemu-ppc64le-static; LINKER=ld.lld ;;
    zarch) MODE=compile; TARGET_CFLAGS=(--target=s390x-linux-gnu); QEMU=qemu-s390x-static; LINKER=ld.lld ;;
    s390|s370|s370_xa) MODE=compile; HEX_FLOAT=1 ;;
    *) echo "unknown --arch=$ARCH" >&2; exit 2 ;;
esac
RUNTIME=$MODE
[ "$MODE" = compile ] && RUNTIME=none
[ -n "$QEMU" ] && RUNTIME=qemu

OUT="$SAMPLE/tests/output/$ARCH"
rm -rf "$OUT"
mkdir -p "$OUT/coblib"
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

# coblib for the target: hosted (os_posix.c) or freestanding (os_linux.c).
COBLIB_OBJECTS=()
build_coblib() {
    local sources
    read -r -a sources <<< "$(make -s --no-print-directory -C "$SAMPLE" coblib-names)"
    local flags=(-std=c11 -O2 -Wall -Wextra)
    if [ "$RUNTIME" = qemu ]; then
        sources+=(os_linux)
        flags+=(-ffreestanding -fno-builtin -fno-stack-protector)
    else
        sources+=(os_posix)
        flags+=(-D_POSIX_C_SOURCE=200809L)
    fi
    for source in "${sources[@]}"; do
        "$CC" "${TARGET_CFLAGS[@]}" "${flags[@]}" -c "$SAMPLE/coblib/$source.c" -o "$OUT/coblib/$source.o" || return 1
        COBLIB_OBJECTS+=("$OUT/coblib/$source.o")
    done
    if [ "$RUNTIME" = qemu ]; then
        for helper in mem rt; do
            "$CC" "${TARGET_CFLAGS[@]}" -O1 -w -ffreestanding -fno-builtin -fno-stack-protector \
                -c "$ROOT/bench/ir/qemu/$helper.c" -o "$OUT/coblib/qemu_$helper.o" || return 1
            COBLIB_OBJECTS+=("$OUT/coblib/qemu_$helper.o")
        done
    fi
}

# Links objects into $1 for the target.
link_program() {
    local binary=$1
    shift
    if [ "$RUNTIME" = qemu ]; then
        "$LINKER" -static -e _start -o "$binary" "$@" "${COBLIB_OBJECTS[@]}"
    else
        "$CC" "${TARGET_CFLAGS[@]}" -o "$binary" "$@" "${COBLIB_OBJECTS[@]}"
    fi
}

run_program() {
    if [ "$RUNTIME" = qemu ]; then
        timeout 20 "$QEMU" "$@"
    else
        timeout 20 "$@"
    fi
}

if [ "$RUNTIME" != none ]; then
    if ! build_coblib; then
        echo "FAIL building coblib for $ARCH"
        exit 1
    fi
    for unit_source in "$SAMPLE"/tests/unit/*_test.c; do
        unit="$OUT/$(basename "$unit_source" .c)"
        if "$CC" "${TARGET_CFLAGS[@]}" -std=c11 -O2 -Wall -Wextra -ffreestanding -fno-builtin -c \
                "$unit_source" -o "$unit.o" && link_program "$unit" "$unit.o" &&
           (cd "$OUT" && run_program "$unit" > "$unit.log" 2>&1); then
            passes=$((passes + 1))
        else
            fail "coblib unit checks $(basename "$unit") ($ARCH): $(tail -3 "$unit.log" 2>/dev/null | tr '\n' ' ')"
        fi
    done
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
    if [ -f "$dir/helper.c" ] && [ "$MODE" != compile ]; then
        if ! "$CC" "${TARGET_CFLAGS[@]}" -std=c11 -O1 -Wall -Wextra -ffreestanding -fno-builtin -I"$SAMPLE/coblib" \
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
        if ! "$COBCY" -arch="$ARCH" "${CPU_FLAGS[@]}" "$opt" -no-main -o "$work/module_$module_name.s" "$module" \
                > "$work/module_$module_name.log" 2>&1; then
            fail "$name $opt: cobcy failed on module $module_name: $(head -3 "$work/module_$module_name.log" | tr '\n' ' ')"
            return
        fi
        [ "$MODE" = compile ] && continue
        if ! "$CC" "${TARGET_CFLAGS[@]}" -c "$work/module_$module_name.s" -o "$work/module_$module_name.o" 2> "$work/module_$module_name.as.log"; then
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
        if [ "$HEX_FLOAT" = 1 ] && [ -f "$dir/$program.ieee" ]; then
            if "$COBCY" -arch="$ARCH" "${CPU_FLAGS[@]}" "$opt" "${flags[@]}" -o "$work/$program.s" "$cob" > "$work/$program.log" 2>&1 ||
               ! grep -q "need IEEE 754 floating point" "$work/$program.log"; then
                fail "$name $opt: $program has COMP-1 or COMP-2 items and must be rejected on $ARCH"
                return
            fi
            continue
        fi
        if ! "$COBCY" -arch="$ARCH" "${CPU_FLAGS[@]}" "$opt" "${flags[@]}" -print-spool=printer.out -print-command= -o "$work/$program.s" "$cob" \
                > "$work/$program.log" 2>&1; then
            fail "$name $opt: cobcy failed on $program: $(head -3 "$work/$program.log" | tr '\n' ' ')"
            return
        fi
        if [ "$MODE" = compile ]; then
            if [ ! -s "$work/$program.s" ]; then
                fail "$name $opt: no output for $program"
                return
            fi
            continue
        fi
        if ! "$CC" "${TARGET_CFLAGS[@]}" -c "$work/$program.s" -o "$work/$program.o" 2> "$work/$program.as.log" ||
           ! link_program "$work/$program" "$work/$program.o" "${helper[@]}" 2> "$work/$program.ld.log"; then
            fail "$name $opt: $program does not assemble or link: $(head -3 "$work/$program".*.log | tr '\n' ' ')"
            return
        fi
        local stdin=/dev/null
        [ -f "$dir/$program.stdin" ] && stdin="$dir/$program.stdin"
        (cd "$run" && run_program "$work/$program" < "$stdin" >> "$work/transcript" 2>&1
         echo "[exit $?]" >> "$work/transcript")
    done
    if [ "$MODE" != compile ]; then
        if ! diff -u "$dir/expected" "$work/transcript" > "$work/transcript.diff"; then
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
            else
                passes=$((passes - 1))
                fail "XPASS $name $opt: remove it from tests/known_failures"
            fi
        else
            run_test "$SAMPLE/tests/exec/$name" "$opt"
        fi
    done
done

if [ "$ARCH" = x86_64 ]; then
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

echo "$ARCH: $passes passed, $failures failed"
[ $failures -eq 0 ]
