#!/usr/bin/env bash
# Aggregate ABI execution conformance: ANVIL code from
# tests/aggregate_abi_codegen.c calls and is called by
# tests/aggregate_abi_shim.c built with the platform compiler.  The host's
# target (tests/host_arch.sh) runs natively, i386 also through cc -m32 on an
# x86-64 host, other targets through clang, ld.lld and qemu-user as
# freestanding Linux programs, m68k through GCC and qemu-user on each CPU
# model, each unoptimized and at -O2.  A target is skipped when
# its toolchain or emulator is missing; any failure fails the run.
#
# Usage: run_aggregate_abi.sh <build-dir>
set -uo pipefail

gen="${1:-build}/tests/aggregate_abi_codegen"
cc=cc
clang=clang
lld=ld.lld
tmpdir="$(mktemp -d /tmp/anvil-aggregate-abi.XXXXXX)"
trap 'rm -rf "$tmpdir"' EXIT
failed=0
opt=""

have() { command -v "$1" >/dev/null 2>&1; }

qemu_for() {
    local name
    for name in "qemu-$1" "qemu-$1-static"; do
        if have "$name"; then
            echo "$name"
            return 0
        fi
    done
    return 1
}

generate() {    # target
    "$gen" "$1" "$tmpdir/$1.s" $opt >"$tmpdir/$1.gen.log" 2>&1
    local status=$?
    if [ "$status" -eq 2 ]; then
        echo "aggregate ABI $1${opt:+ $opt}: skipped (target does not lower BYVAL/SRET)"
    elif [ "$status" -ne 0 ]; then
        echo "aggregate ABI $1${opt:+ $opt}: FAILED (generator)"
        cat "$tmpdir/$1.gen.log"
        failed=1
    fi
    return "$status"
}

report() {      # target status
    if [ "$2" -eq 0 ]; then
        echo "aggregate ABI $1${opt:+ $opt}: passed"
    else
        echo "aggregate ABI $1${opt:+ $opt}: FAILED (check $2)"
        failed=1
    fi
}

native() {      # target cc-flags...
    local target="$1"
    shift
    if ! echo 'int main(void){return 0;}' | "$cc" "$@" -x c - -o "$tmpdir/probe" >/dev/null 2>&1; then
        echo "aggregate ABI $target${opt:+ $opt}: skipped (no $cc $* toolchain)"
        return
    fi
    generate "$target" || return
    if ! "$cc" "$@" $(static_link_flags "$host_arch") "$tmpdir/$target.s" tests/aggregate_abi_shim.c -o "$tmpdir/$target"; then
        echo "aggregate ABI $target${opt:+ $opt}: FAILED (link)"
        failed=1
        return
    fi
    "$tmpdir/$target"
    report "$target" $?
}

emulated() {    # target triple qemu-name linker clang-flags...
    local target="$1" triple="$2" qemu linker="$4"
    if ! qemu="$(qemu_for "$3")"; then
        echo "aggregate ABI $target${opt:+ $opt}: skipped (qemu-$3 unavailable)"
        return
    fi
    shift 4
    if ! have "$clang" || ! have "$linker"; then
        echo "aggregate ABI $target${opt:+ $opt}: skipped ($clang/$linker unavailable)"
        return
    fi
    generate "$target" || return
    local asflags=(--target="$triple" "$@")
    local flags=("${asflags[@]}" -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic)
    if ! "$clang" "${asflags[@]}" -c "$tmpdir/$target.s" -o "$tmpdir/$target.anvil.o" ||
       ! "$clang" "${flags[@]}" -DAGGREGATE_ABI_FREESTANDING -c tests/aggregate_abi_shim.c -o "$tmpdir/$target.shim.o" ||
       ! "$clang" "${flags[@]}" -c tests/platform/freestanding_start.c -o "$tmpdir/$target.start.o" ||
       ! "$linker" -static -e _start "$tmpdir/$target.start.o" "$tmpdir/$target.shim.o" \
            "$tmpdir/$target.anvil.o" -o "$tmpdir/$target"; then
        echo "aggregate ABI $target${opt:+ $opt}: FAILED (build)"
        failed=1
        return
    fi
    "$qemu" "$tmpdir/$target"
    report "$target" $?
}

# gnu_helpers: the helper objects (into `helpers`) for gnu_emulated.
source "$(dirname "${BASH_SOURCE[0]}")/gnu_helpers.sh"
source "$(dirname "${BASH_SOURCE[0]}")/host_arch.sh"

# A target clang has no back end for, through the GNU cross compiler
# (<triple>-gcc and its linker) and qemu-user emulating `qemu-model`.  The
# run-time helpers come from bench/ir/qemu (libgcc's multilibs do not cover
# every CPU model), its floating-point routines too where `soft-float` is 1.
gnu_emulated() {    # target triple qemu-name qemu-model soft-float gcc-flags...
    local target="$1" triple="$2" qemu model="$4" soft="$5" gcc="$2-gcc"
    if ! qemu="$(qemu_for "$3")"; then
        echo "aggregate ABI $target${opt:+ $opt}: skipped (qemu-$3 unavailable)"
        return
    fi
    shift 5
    if ! have "$gcc"; then
        echo "aggregate ABI $target${opt:+ $opt}: skipped ($gcc unavailable)"
        return
    fi
    generate "$target" || return
    local flags=("$@" -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic)
    if ! "$gcc" "$@" -c "$tmpdir/$target.s" -o "$tmpdir/$target.anvil.o" ||
       ! "$gcc" "${flags[@]}" -DAGGREGATE_ABI_FREESTANDING -c tests/aggregate_abi_shim.c -o "$tmpdir/$target.shim.o" ||
       ! "$gcc" "${flags[@]}" -c tests/platform/freestanding_start.c -o "$tmpdir/$target.start.o" ||
       ! gnu_helpers "$gcc" "$tmpdir/$target" "$soft" "${flags[@]}" ||
       ! "$gcc" "$@" -nostdlib -static -e _start "$tmpdir/$target.start.o" "$tmpdir/$target.shim.o" \
            "$tmpdir/$target.anvil.o" "${helpers[@]}" -o "$tmpdir/$target"; then
        echo "aggregate ABI $target${opt:+ $opt}: FAILED (build)"
        failed=1
        return
    fi
    "$qemu" -cpu "$model" "$tmpdir/$target"
    report "$target" $?
}

for opt in "" -O2; do
    # The host runs its own target and, on x86-64, i386 natively (tests/host_arch.sh).
    [ -n "$host_runtime_target" ] || echo "aggregate ABI host: skipped (no ANVIL target for this host)"
    while read -r target flags; do
        [ -n "$target" ] || continue
        native "$target" $flags < /dev/null
        # The x87 unit: the i486's doubles live there.
        [ "$target" = i386 ] && native i386-i486 $flags < /dev/null
    done <<< "$(host_native_runtimes)"
    emulated aarch64 aarch64-linux-gnu aarch64 "$lld"
    emulated ppc32 powerpc-linux-gnu ppc "$lld"
    # ld.lld does not link the ELFv1 ABI.
    emulated ppc64 powerpc64-linux-gnu ppc64 powerpc64-linux-gnu-ld -mabi=elfv1
    emulated ppc64le powerpc64le-linux-gnu ppc64le "$lld" -mabi=elfv2
    emulated s390x s390x-linux-gnu s390x "$lld"
    # The FPR-GR transfers (LDGR, LGDR): the z10 model.
emulated s390x-z10 s390x-linux-gnu s390x "$lld" -march=z10
# Every m68k CPU model on qemu's model of it (gnu_m68k_model).
    for cpu in "${gnu_m68k_models[@]}"; do
        gnu_m68k_model "$cpu"
        gnu_emulated "m68k-$cpu" m68k-linux-gnu m68k "$qemu_model" "$soft_float" -mcpu="$cpu"
    done
done
exit "$failed"
