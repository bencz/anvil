#!/usr/bin/env bash
# Decimal operations on every target that runs here: ANVIL code from
# tests/decimal_runtime_codegen.c, called by tests/decimal_runtime_shim.c
# built with the platform compiler and linked with runtime/anvil_decimal.c.
# The host's target (tests/host_arch.sh) runs natively; on an x86-64 host
# i386 also through cc -m32 and Win64 through MinGW-w64 and Wine; other
# targets through clang, ld.lld and qemu-user as freestanding Linux
# programs, PowerPC also for POWER8 and POWER9 (their BCD instructions)
# under qemu's models of them, m68k through GCC and qemu-user on each CPU
# model.  Each target runs the code generated at -O0 (the routines' calls,
# the backend's own decimal instructions) and at -O2 (the integer expansion
# where the backend takes it).  A target is skipped when its toolchain or
# emulator is missing; any failure fails the run.
#
# Usage: run_decimal_runtime.sh <build-dir>
set -uo pipefail

gen="${1:-build}/tests/decimal_runtime_codegen"
cc=cc
clang=clang
lld=ld.lld
tmpdir="$(mktemp -d /tmp/anvil-decimal.XXXXXX)"
trap 'rm -rf "$tmpdir"' EXIT
failed=0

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
    "$gen" "$1" "$tmpdir/$1.s" ${level:+"$level"} >"$tmpdir/$1.gen.log" 2>&1
    local status=$?
    if [ "$status" -ne 0 ]; then
        echo "decimal $1 ${level:--O0}: FAILED (generator)"
        cat "$tmpdir/$1.gen.log"
        failed=1
    fi
    return "$status"
}

report() {      # target status
    if [ "$2" -eq 0 ]; then
        echo "decimal $1 ${level:--O0}: passed"
    else
        echo "decimal $1 ${level:--O0}: FAILED (check $2)"
        failed=1
    fi
}

native() {      # target cc-flags...
    local target="$1"
    shift
    if ! echo 'int main(void){return 0;}' | "$cc" "$@" -x c - -o "$tmpdir/probe" >/dev/null 2>&1; then
        echo "decimal $target: skipped (no $cc $* toolchain)"
        return
    fi
    generate "$target" || return
    if ! "$cc" "$@" $(static_link_flags "$host_arch") "$tmpdir/$target.s" tests/decimal_runtime_shim.c runtime/anvil_decimal.c -o "$tmpdir/$target"; then
        echo "decimal $target: FAILED (link)"
        failed=1
        return
    fi
    "$tmpdir/$target"
    report "$target" $?
}

emulated() {    # target triple qemu-name linker clang-flags...
    local target="$1" triple="$2" qemu linker="$4"
    if ! qemu="$(qemu_for "$3")"; then
        echo "decimal $target: skipped (qemu-$3 unavailable)"
        return
    fi
    shift 4
    if ! have "$clang" || ! have "$linker"; then
        echo "decimal $target: skipped ($clang/$linker unavailable)"
        return
    fi
    generate "$target" || return
    local asflags=(--target="$triple" "$@")
    local flags=("${asflags[@]}" -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic)
    if ! "$clang" "${asflags[@]}" -c "$tmpdir/$target.s" -o "$tmpdir/$target.anvil.o" ||
       ! "$clang" "${flags[@]}" -DDECIMAL_FREESTANDING -c tests/decimal_runtime_shim.c -o "$tmpdir/$target.shim.o" ||
       ! "$clang" "${flags[@]}" -c runtime/anvil_decimal.c -o "$tmpdir/$target.runtime.o" ||
       ! "$clang" "${flags[@]}" -c tests/platform/freestanding_start.c -o "$tmpdir/$target.start.o" ||
       ! "$linker" -static -e _start "$tmpdir/$target.start.o" "$tmpdir/$target.shim.o" \
            "$tmpdir/$target.runtime.o" "$tmpdir/$target.anvil.o" -o "$tmpdir/$target"; then
        echo "decimal $target: FAILED (build)"
        failed=1
        return
    fi
    "$qemu" ${qemu_cpu[@]+"${qemu_cpu[@]}"} "$tmpdir/$target"
    report "$target" $?
}

# The CPU qemu emulates for the next emulated targets (none: its default).
qemu_cpu=()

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
        echo "decimal $target: skipped (qemu-$3 unavailable)"
        return
    fi
    shift 5
    if ! have "$gcc"; then
        echo "decimal $target: skipped ($gcc unavailable)"
        return
    fi
    generate "$target" || return
    local flags=("$@" -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic)
    if ! "$gcc" "$@" -c "$tmpdir/$target.s" -o "$tmpdir/$target.anvil.o" ||
       ! "$gcc" "${flags[@]}" -DDECIMAL_FREESTANDING -c tests/decimal_runtime_shim.c -o "$tmpdir/$target.shim.o" ||
       ! "$gcc" "${flags[@]}" -c runtime/anvil_decimal.c -o "$tmpdir/$target.runtime.o" ||
       ! "$gcc" "${flags[@]}" -c tests/platform/freestanding_start.c -o "$tmpdir/$target.start.o" ||
       ! gnu_helpers "$gcc" "$tmpdir/$target" "$soft" "${flags[@]}" ||
       ! "$gcc" "$@" -nostdlib -static -e _start "$tmpdir/$target.start.o" "$tmpdir/$target.shim.o" \
            "$tmpdir/$target.runtime.o" "$tmpdir/$target.anvil.o" "${helpers[@]}" -o "$tmpdir/$target"; then
        echo "decimal $target: FAILED (build)"
        failed=1
        return
    fi
    "$qemu" -cpu "$model" "$tmpdir/$target"
    report "$target" $?
}

windows() {
    local mingw=x86_64-w64-mingw32-gcc
    if ! have "$mingw" || ! have wine; then
        echo "decimal win64: skipped (MinGW-w64 or Wine unavailable)"
        return
    fi
    generate win64 || return
    if ! CCACHE_DISABLE=1 "$mingw" -O2 "$tmpdir/win64.s" tests/decimal_runtime_shim.c runtime/anvil_decimal.c -o "$tmpdir/win64.exe"; then
        echo "decimal win64: FAILED (link)"
        failed=1
        return
    fi
    WINEDEBUG=-all WINEDLLOVERRIDES="winex11.drv,winewayland.drv=d" wine "$tmpdir/win64.exe" >/dev/null 2>&1
    report win64 $?
}

run_all() {
    # The host runs its own target and, on x86-64, i386 natively (tests/host_arch.sh, host_runs).
    if [ -n "$host_runtime_target" ]; then
        native "$host_runtime_target"
    else
        echo "decimal host ${level:--O0}: skipped (no ANVIL target for this host)"
    fi
    if [ "$host_arch" != x86 ] && x86_flags=$(host_runs x86); then
        native i386 $x86_flags
    fi
    [ "$host_arch" = x86_64 ] && windows
    emulated aarch64 aarch64-linux-gnu aarch64 "$lld"
    emulated ppc32 powerpc-linux-gnu ppc "$lld"
    # ld.lld does not link the ELFv1 ABI.
    emulated ppc64 powerpc64-linux-gnu ppc64 powerpc64-linux-gnu-ld -mabi=elfv1
    emulated ppc64le powerpc64le-linux-gnu ppc64le "$lld" -mabi=elfv2
    # POWER8 and POWER9 perform decimal operations in their BCD instructions.
    qemu_cpu=(-cpu power8)
    emulated ppc64-power8 powerpc64-linux-gnu ppc64 powerpc64-linux-gnu-ld -mabi=elfv1
    emulated ppc64le-power8 powerpc64le-linux-gnu ppc64le "$lld" -mabi=elfv2
    qemu_cpu=(-cpu power9)
    emulated ppc64-power9 powerpc64-linux-gnu ppc64 powerpc64-linux-gnu-ld -mabi=elfv1
    emulated ppc64le-power9 powerpc64le-linux-gnu ppc64le "$lld" -mabi=elfv2
    # Every m68k CPU model on qemu's model of it (gnu_m68k_model).
    for cpu in "${gnu_m68k_models[@]}"; do
        gnu_m68k_model "$cpu"
        gnu_emulated "m68k-$cpu" m68k-linux-gnu m68k "$qemu_model" "$soft_float" -mcpu="$cpu"
    done
}

for level in "" -O2; do
    qemu_cpu=()
    run_all
done
exit "$failed"
