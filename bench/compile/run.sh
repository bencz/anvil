#!/usr/bin/env bash
# Compile time of MCC against clang on large functions: the csmith 2.4.0
# programs of seeds 9, 12 and 31 (default options, kept verbatim as
# csmith_<seed>.c, so the inputs stay fixed whatever csmith is installed).
# Their long functions with many values replaced one at a time are what the
# optimizer's use index (doc/OPTIMIZATION.md, "Architecture") serves.  Each
# program is compiled to x86-64 assembly by MCC and by clang (-S), at every
# level asked, --runs times; the best and the median wall time of each are
# reported in milliseconds, side by side.  The programs include csmith's
# runtime header, csmith.h (Fedora's csmith-devel), found with
# --csmith-include.
#
# Usage: bench/compile/run.sh [--levels=1,2] [--runs=3] [--mcc=PATH] [--cc=clang] [--csmith-include=/usr/include] [program ...]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DIR="$ROOT/bench/compile"
LEVELS=1,2; RUNS=3; MCC="$ROOT/samples/mcc/mcc"; CC=clang; CSMITH_INCLUDE=/usr/include; PROGRAMS=()
for arg in "$@"; do
    case "$arg" in
        --levels=*) LEVELS="${arg#--levels=}" ;;
        --runs=*) RUNS="${arg#--runs=}" ;;
        --mcc=*) MCC="${arg#--mcc=}" ;;
        --cc=*) CC="${arg#--cc=}" ;;
        --csmith-include=*) CSMITH_INCLUDE="${arg#--csmith-include=}" ;;
        -h|--help) sed -n '2,13p' "$0"; exit 0 ;;
        *) PROGRAMS+=("$arg") ;;
    esac
done
[ -f "$CSMITH_INCLUDE/csmith.h" ] || { echo "no csmith.h in $CSMITH_INCLUDE (--csmith-include=DIR)" >&2; exit 2; }
[ -x "$MCC" ] || { echo "no MCC at $MCC (make -C samples/mcc, or --mcc=PATH)" >&2; exit 2; }
[ ${#PROGRAMS[@]} -gt 0 ] || PROGRAMS=(csmith_9 csmith_12 csmith_31 diamonds)

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# BEST and MEDIAN: the best and the median of RUNS wall times of "$@", in
# milliseconds.
measure() {
    local times=() start end
    for _ in $(seq "$RUNS"); do
        start=$(date +%s%N)
        if ! "$@" > "$WORK/out.log" 2>&1; then
            echo "failed: $*" >&2
            cat "$WORK/out.log" >&2
            exit 1
        fi
        end=$(date +%s%N)
        times+=($(( (end - start) / 1000000 )))
    done
    local sorted
    sorted=$(printf '%s\n' "${times[@]}" | sort -n)
    BEST=$(echo "$sorted" | head -n 1)
    MEDIAN=$(echo "$sorted" | sed -n "$(( (RUNS + 1) / 2 ))p")
}

printf '%-10s %-5s %12s %12s %12s %12s\n' program level "clang best" "clang median" "MCC best" "MCC median"
for program in "${PROGRAMS[@]}"; do
    source="$DIR/$program.c"
    [ -f "$source" ] || { echo "no program $source" >&2; exit 2; }
    for level in ${LEVELS//,/ }; do
        # A clang reached through ccache would time its cache.
        measure env CCACHE_DISABLE=1 "$CC" -std=c99 -w -O"$level" -I"$CSMITH_INCLUDE" -S "$source" -o "$WORK/clang.s"
        clang_best=$BEST; clang_median=$MEDIAN
        measure "$MCC" -std=c99 -O"$level" -I"$CSMITH_INCLUDE" -I"$ROOT/samples/mcc/includes" "$source" -o "$WORK/mcc.s"
        printf '%-10s -O%-3s %12s %12s %12s %12s\n' "$program" "$level" "$clang_best" "$clang_median" "$BEST" "$MEDIAN"
    done
done
