#!/bin/sh
# Debug information must not change the code: each exec test compiled with
# -g, its debug information removed (the `.file` and `.loc` directives, the
# labels of the debug entries and the debug sections), is the text compiled
# without -g, on targets of each DWARF form (DWARF 5 for ELF, DWARF 4 for
# Mach-O and COFF) and each PowerPC ABI, at -O0 and -O2.  The -g text
# carries rows and a compile unit.  A source a target does not compile is
# counted as skipped.
#
# Usage: run_debug_info_tests.sh [MCC] [OUTPUT_DIR]

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ARCHES="x86_64 x86 x86_64_windows arm64 arm64_macos ppc32 ppc64 ppc64le"

# The text in $1 without its debug information.
strip_debug() {
    awk -f "$SCRIPT_DIR/../../../tests/strip_debug.awk" "$1"
}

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
    for arch in $ARCHES; do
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
               strip_debug "$debug" | cmp -s - "$plain"; then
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
RESULTS="$OUTPUT_DIR/results"
ls "$SCRIPT_DIR"/exec/*.c | xargs -P "$JOBS" -n 1 sh "$SCRIPT_DIR/run_debug_info_tests.sh" --one "$MCC" "$OUTPUT_DIR" > "$RESULTS"
passed=$(grep -c '^ok$' "$RESULTS")
failed=$(grep -c '^FAIL' "$RESULTS")
skipped=$(grep -c '^skipped$' "$RESULTS")
grep '^FAIL' "$RESULTS" | sed 's/^/  /'
rm -f "$RESULTS"
echo "  Debug information: $passed unchanged, $failed changed, $skipped not compiled"
test "$failed" -eq 0 && test "$passed" -gt 0
