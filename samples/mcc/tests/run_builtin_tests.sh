#!/bin/sh
# The memory routines and -fno-builtin, on every MCC target, at -O2: each
# source of builtins/ is compiled with and without the flag and its calls of
# memcpy, memset, memmove and memcmp are counted.
#   memory_routines.c    the four routines on small constant sizes: no call
#                        remains (ANVIL expands the block operations), and
#                        the four calls stay under -fno-builtin;
#   memory_builtins.c    their __builtin_ forms: no call either way;
#   memory_nonstandard.c two of the names declared with another shape:
#                        ordinary functions, both calls stay either way;
#   memory_builtin_mismatch.c  a builtin declared with another prototype:
#                        the compilation fails.
#
# Usage: run_builtin_tests.sh [MCC] [OUTPUT_DIR]

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
MCC=${1:-"$SCRIPT_DIR/../mcc"}
OUTPUT_DIR=${2:-"$SCRIPT_DIR/output/builtins"}
ARCHES="x86_64 x86 x86_64_windows arm64 arm64_macos ppc32 ppc64 ppc64le zarch s390 s370_xa s370"
# A call: GNU syntax (call, bl, an underscore on Mach-O) or HLASM (the entry
# address loaded into R15, then BALR).
CALL='^[[:space:]]+((call|calll|bl)[[:space:]]+_?(memcpy|memset|memmove|memcmp)\b|L(ARL)?[[:space:]]+R15,(=V\()?(MEMCPY|MEMSET|MEMMOVE|MEMCMP)\b)'
mkdir -p "$OUTPUT_DIR"

failed=0
check() {
    arch=$1
    source=$2
    flag=$3
    expected=$4
    output="$OUTPUT_DIR/$source.$arch$flag.s"
    if ! "$MCC" -arch="$arch" -std=c11 -I"$SCRIPT_DIR/../includes" -O2 $flag -o "$output" "$SCRIPT_DIR/builtins/$source.c" >/dev/null 2>&1; then
        echo "FAIL $arch $source $flag: compilation"
        failed=1
        return
    fi
    calls=$(grep -cE "$CALL" "$output")
    if [ "$calls" -ne "$expected" ]; then
        echo "FAIL $arch $source $flag: $calls routine calls, expected $expected"
        failed=1
    fi
}

for arch in $ARCHES; do
    check "$arch" memory_routines "" 0
    check "$arch" memory_routines -fno-builtin 4
    check "$arch" memory_builtins "" 0
    check "$arch" memory_builtins -fno-builtin 0
    check "$arch" memory_nonstandard "" 2
    check "$arch" memory_nonstandard -fno-builtin 2
    if "$MCC" -arch="$arch" -std=c11 -O2 -o "$OUTPUT_DIR/mismatch.s" "$SCRIPT_DIR/builtins/memory_builtin_mismatch.c" >/dev/null 2>&1; then
        echo "FAIL $arch memory_builtin_mismatch: accepted"
        failed=1
    fi
done
if [ "$failed" -eq 0 ]; then
    echo "Memory builtins: passed"
fi
exit $failed
