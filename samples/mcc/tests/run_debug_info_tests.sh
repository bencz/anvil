#!/bin/sh
# Debug information must not change the code: each exec test compiled with
# -g, its debug information removed (the `.file` and `.loc` directives, the
# labels of the debug entries and the debug sections), is the text compiled
# without -g, on targets of each DWARF form (DWARF 5 for ELF, DWARF 4 for
# Mach-O and COFF), each PowerPC ABI, Linux s390x and m68k, at -O0 and -O2 (the
# debug information removed by tests/strip_debug.c, built with the host cc).
# The -g text carries rows and a compile unit.  A source a target does not
# compile is counted as skipped.  llvm-dwarfdump then verifies the debug
# information of tests/debug/gdb_program.c on each target at -O0 and -O2
# (tests/run_dwarf_verify.sh), and reads whether each function of
# debug/prototypes.c and debug/implicit_c89.c is described as prototyped
# (skipped without clang and llvm-dwarfdump).
#
# Usage: run_debug_info_tests.sh [MCC] [OUTPUT_DIR]

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$SCRIPT_DIR/../../.." && pwd)
# Each target with the triple clang assembles its text for.
TARGETS="x86_64:x86_64-linux-gnu x86:i386-linux-gnu x86_64_windows:x86_64-windows-gnu arm64:aarch64-linux-gnu arm64_macos:arm64-apple-macos
ppc32:powerpc-linux-gnu ppc64:powerpc64-linux-gnu ppc64le:powerpc64le-linux-gnu s390x:s390x-linux-gnu m68k:m68k-linux-gnu"

# One source on every target and level: a line per pair, "ok" or "FAIL ...".
if [ "$1" = "--one" ]; then
    MCC=$2
    OUTPUT_DIR=$3
    source=$4
    name=$(basename "$source" .c)
    std=c11
    case "$name" in
        *_c89) std=c89 ;;
        *_c99) std=c99 ;;
        *_c23) std=c23 ;;
    esac
    for target in $TARGETS; do
        arch=${target%%:*}
        for level in -O0 -O2; do
            plain="$OUTPUT_DIR/$name.$arch$level.s"
            debug="$OUTPUT_DIR/$name.$arch$level.g.s"
            if ! "$MCC" -arch="$arch" -std="$std" -I"$SCRIPT_DIR/../includes" $level -o "$plain" "$source" >/dev/null 2>&1; then
                echo "skipped"
                rm -f "$plain"
                continue
            fi
            if "$MCC" -arch="$arch" -std="$std" -I"$SCRIPT_DIR/../includes" $level -g -o "$debug" "$source" >/dev/null 2>&1 &&
               grep -q '^	\.loc ' "$debug" && grep -q 'debug_info' "$debug" &&
               "$OUTPUT_DIR/strip_debug" "$debug" | cmp -s - "$plain"; then
                echo "ok"
            else
                echo "FAIL $name $arch $level"
            fi
            rm -f "$plain" "$debug"
        done
    done
    exit 0
fi

MCC=${1:-"$SCRIPT_DIR/../mcc"}
OUTPUT_DIR=${2:-"$SCRIPT_DIR/output/debug_info"}
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
mkdir -p "$OUTPUT_DIR"
cc -std=c11 -O2 -I"$ROOT/tests" "$ROOT/tests/strip_debug.c" -o "$OUTPUT_DIR/strip_debug" || exit 1
RESULTS="$OUTPUT_DIR/results"
ls "$SCRIPT_DIR"/exec/*.c | xargs -P "$JOBS" -n 1 sh "$SCRIPT_DIR/run_debug_info_tests.sh" --one "$MCC" "$OUTPUT_DIR" > "$RESULTS"
passed=$(grep -c '^ok$' "$RESULTS")
failed=$(grep -c '^FAIL' "$RESULTS")
skipped=$(grep -c '^skipped$' "$RESULTS")
grep '^FAIL' "$RESULTS" | sed 's/^/  /'
rm -f "$RESULTS"
echo "  Debug information: $passed unchanged, $failed changed, $skipped not compiled"
VERIFY_DIR="$OUTPUT_DIR/verify"
rm -rf "$VERIFY_DIR"
mkdir -p "$VERIFY_DIR"
built=0
for target in $TARGETS; do
    for level in -O0 -O2; do
        if "$MCC" -arch="${target%%:*}" -std=c11 -I"$SCRIPT_DIR/../includes" $level -g -o "$VERIFY_DIR/${target#*:}.gdb_program$level.s" \
            "$ROOT/tests/debug/gdb_program.c" >/dev/null 2>&1; then
            built=$((built + 1))
        else
            echo "  FAIL gdb_program.c ${target%%:*} $level: not compiled"
            failed=$((failed + 1))
        fi
    done
done
sh "$ROOT/tests/run_dwarf_verify.sh" "$VERIFY_DIR" "MCC debug information" || failed=$((failed + 1))
rm -rf "$VERIFY_DIR"

# "name:prototyped " of each function the object $1 describes, sorted.
host_arch_dir="$ROOT/tests"
. "$host_arch_dir/host_arch.sh"
dwarfdump=$(llvm_tool llvm-dwarfdump)
prototypes() {
    "$dwarfdump" --debug-info "$1" | awk '/DW_TAG_subprogram/ {inside = 1; next}
        inside && /DW_AT_name/ {match($0, /"[^"]*"/); name = substr($0, RSTART + 1, RLENGTH - 2)}
        inside && /DW_AT_prototyped/ {print name ":" ($0 ~ /0x01/ ? 1 : 0); inside = 0}' | sort | tr '\n' ' '
}
if command -v clang >/dev/null 2>&1 && [ -n "$dwarfdump" ]; then
    for case in "c11 prototypes declared_first:1 prototyped:1 unprototyped:0" "c23 prototypes declared_first:1 prototyped:1 unprototyped:1" \
                "c89 implicit_c89 caller:1 defined_after:1"; do
        set -- $case
        std=$1
        source=$2
        shift 2
        expected="$* "
        object="$OUTPUT_DIR/$source.$std.o"
        if "$MCC" -std="$std" -g -o "$object.s" "$SCRIPT_DIR/debug/$source.c" >/dev/null 2>&1 && clang -c "$object.s" -o "$object" &&
           [ "$(prototypes "$object")" = "$expected" ]; then
            echo "  Prototyped functions: $source.c -std=$std ok"
        else
            echo "  FAIL prototyped: $source.c -std=$std (expected $expected)"
            failed=$((failed + 1))
        fi
        rm -f "$object" "$object.s"
    done
fi
test "$failed" -eq 0 && test "$passed" -gt 0 && test "$built" -gt 0
