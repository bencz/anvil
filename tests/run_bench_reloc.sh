#!/bin/bash
# bench/ir's relocation model: anvil-bench-gen --print-reloc-model reports
# the model of the kernels' code (static by default on the ELF targets, pie
# with --pie where the backend has that form, static on the others), and
# bench/ir/run.sh gives its kernels the reference's model: anvil-bench-gen
# --pie's code beside a position-independent reference (-fPIE), its default
# code beside a position-dependent one (-fno-pie).  The rare kernel calls a
# function of its driver, a call whose form follows the model on x86-64.
# That kernel runs once beside each reference on the host (tests/host_arch.sh),
# measuring nothing (run.sh --check), with clang as the reference compiler.
# Usage: tests/run_bench_reloc.sh [GENERATOR] (anvil-bench-gen; default: the
# one make bench-ir builds).
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/host_arch.sh"
GEN="${1:-}"
if [ -z "$GEN" ]; then
    make -s -C "$ROOT" bench-ir > /dev/null || exit 1
    GEN="$ROOT/build/bench_ir/anvil-bench-gen"
fi
tmpdir="$(mktemp -d /tmp/anvil-bench-reloc.XXXXXX)"
trap 'rm -rf "$tmpdir"' EXIT
status=0

check() {      # what found expected
    if [ "$2" != "$3" ]; then
        echo "bench/ir relocation model, $1: '$2', expected '$3'"
        status=1
    fi
}

for arch in x86_64 x86 arm64 ppc32 ppc64 ppc64le s390x m68k; do
    check "$arch" "$("$GEN" rare /dev/null --arch="$arch" -O2 --print-reloc-model)" static
    pie=pie
    case "$arch" in s390x|m68k) pie=static ;; esac
    check "$arch --pie" "$("$GEN" rare /dev/null --arch="$arch" -O2 --pie --print-reloc-model)" "$pie"
done

if [ -z "$host_arch" ] || ! "$GEN" rare /dev/null --arch="$host_arch" -O2 --print-reloc-model > /dev/null 2>&1; then
    echo "bench/ir relocation model on the host: skipped (no bench/ir target for this host)"
elif ! command -v clang > /dev/null 2>&1; then
    echo "bench/ir relocation model on the host: skipped (clang unavailable)"
else
    # run.sh names the generator's flags (its CPU model for the target among
    # them): --pie exactly beside the position-independent reference, and the
    # kernel's code is the code of those flags.
    for ref in -fPIE -fno-pie; do
        if ! bash "$ROOT/bench/ir/run.sh" --check --cc=clang --gen="$GEN" --ref-cflags="$ref" --asm="$tmpdir/asm" rare > "$tmpdir/run.log" 2>&1; then
            cat "$tmpdir/run.log"
            check "run.sh --ref-cflags=$ref" failed passed
            continue
        fi
        read -r -a flags <<< "$(sed -n 's/^kernels: anvil-bench-gen KERNEL OUT.s //p' "$tmpdir/run.log")"
        if [ ${#flags[@]} -eq 0 ]; then
            check "run.sh --ref-cflags=$ref, the generator's flags" none printed
            continue
        fi
        pie=no
        [[ " ${flags[*]} " == *" --pie "* ]] && pie=yes
        expected=no
        [ "$ref" = -fPIE ] && expected=yes
        check "run.sh --ref-cflags=$ref, --pie" "$pie" "$expected"
        if ! "$GEN" rare "$tmpdir/expected.s" "${flags[@]}"; then
            check "anvil-bench-gen rare ${flags[*]}" failed passed
            continue
        fi
        cmp -s "$tmpdir/expected.s" "$tmpdir/asm/$host_arch/rare.anvil.s" ||
            check "run.sh --ref-cflags=$ref" "other code" "anvil-bench-gen ${flags[*]}'s"
    done
fi
[ "$status" = 0 ] && echo "bench/ir relocation model: the kernels' model and the reference's agree"
exit "$status"
