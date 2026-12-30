#!/usr/bin/env bash
# Block memory operations on every target that runs here: ANVIL code from
# tests/mem_runtime_codegen.c (optimized inline, optimized with routines,
# unoptimized), called by tests/mem_runtime_shim.c built with the platform
# compiler.  The host's target (tests/host_arch.sh) runs natively, on an
# x86-64 host x86_64 and i386 (cc and cc -m32), the others through clang,
# the linker and qemu-user as freestanding Linux programs
# (m68k through GCC, which clang lacks, on every CPU model qemu emulates);
# each target also for CPU models with other vector units.  A target is
# skipped when its toolchain or emulator is missing; any failure fails the
# run.
#
# Usage: run_mem_runtime.sh <build-dir>
set -uo pipefail

gen="${1:-build}/tests/mem_runtime_codegen"
cc=cc
clang=clang
lld=ld.lld
tmpdir="$(mktemp -d /tmp/anvil-mem.XXXXXX)"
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

generate() {    # label target cpu
    local mode prefix
    for mode in inline:p routine:r o0:z; do
        prefix="${mode#*:}"
        if ! "$gen" "$2" "$3" "${mode%:*}" "$prefix" "$tmpdir/$1.$prefix.s" >"$tmpdir/$1.gen.log" 2>&1; then
            echo "mem $1: FAILED (generator, ${mode%:*})"
            cat "$tmpdir/$1.gen.log"
            failed=1
            return 1
        fi
    done
}

report() {      # label status
    if [ "$2" -eq 0 ]; then
        echo "mem $1: passed"
    else
        echo "mem $1: FAILED (check $2)"
        failed=1
    fi
}

native() {      # label target cpu cc-flags...
    local label="$1" target="$2" cpu="$3"
    shift 3
    if ! echo 'int main(void){return 0;}' | "$cc" "$@" -x c - -o "$tmpdir/probe" >/dev/null 2>&1; then
        echo "mem $label: skipped (no $cc $* toolchain)"
        return
    fi
    generate "$label" "$target" "$cpu" || return
    if ! "$cc" "$@" $(static_link_flags "$host_arch") -O1 "$tmpdir/$label".[prz].s tests/mem_runtime_shim.c -o "$tmpdir/$label"; then
        echo "mem $label: FAILED (link)"
        failed=1
        return
    fi
    "$tmpdir/$label"
    report "$label" $?
}

emulated() {    # label target cpu qemu-cpu triple qemu-name linker clang-flags...
    local label="$1" target="$2" cpu="$3" qemu_cpu="$4" triple="$5" qemu linker="$7"
    if ! qemu="$(qemu_for "$6")"; then
        echo "mem $label: skipped (qemu-$6 unavailable)"
        return
    fi
    shift 7
    if ! have "$clang" || ! have "$linker"; then
        echo "mem $label: skipped ($clang/$linker unavailable)"
        return
    fi
    generate "$label" "$target" "$cpu" || return
    local asflags=(--target="$triple" "$@")
    local flags=("${asflags[@]}" -O1 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic)
    local objects=() prefix
    for prefix in p r z; do
        if ! "$clang" "${asflags[@]}" -c "$tmpdir/$label.$prefix.s" -o "$tmpdir/$label.$prefix.o"; then
            echo "mem $label: FAILED (assembly)"
            failed=1
            return
        fi
        objects+=("$tmpdir/$label.$prefix.o")
    done
    if ! "$clang" "${flags[@]}" -DMEM_FREESTANDING -c tests/mem_runtime_shim.c -o "$tmpdir/$label.shim.o" ||
       ! "$clang" "${flags[@]}" -c tests/platform/freestanding_start.c -o "$tmpdir/$label.start.o" ||
       ! "$linker" -static -e _start "$tmpdir/$label.start.o" "$tmpdir/$label.shim.o" "${objects[@]}" -o "$tmpdir/$label"; then
        echo "mem $label: FAILED (build)"
        failed=1
        return
    fi
    local cpu_flags=()
    if [ "$qemu_cpu" != - ]; then
        cpu_flags=(-cpu "$qemu_cpu")
    fi
    "$qemu" ${cpu_flags[@]+"${cpu_flags[@]}"} "$tmpdir/$label"
    report "$label" $?
}

# gnu_helpers: the helper objects (into `helpers`) for gnu_emulated.
source "$(dirname "${BASH_SOURCE[0]}")/gnu_helpers.sh"
source "$(dirname "${BASH_SOURCE[0]}")/host_arch.sh"

# A target clang has no back end for, through the GNU cross compiler
# (<triple>-gcc and its linker) and qemu-user emulating `qemu-model`.
gnu_emulated() {    # label target cpu triple qemu-name qemu-model soft-float gcc-flags...
    local label="$1" target="$2" cpu="$3" qemu model="$6" soft="$7" gcc="$4-gcc"
    if ! qemu="$(qemu_for "$5")"; then
        echo "mem $label: skipped (qemu-$5 unavailable)"
        return
    fi
    shift 7
    if ! have "$gcc"; then
        echo "mem $label: skipped ($gcc unavailable)"
        return
    fi
    generate "$label" "$target" "$cpu" || return
    local flags=("$@" -O1 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic)
    local objects=() prefix
    for prefix in p r z; do
        if ! "$gcc" "$@" -c "$tmpdir/$label.$prefix.s" -o "$tmpdir/$label.$prefix.o"; then
            echo "mem $label: FAILED (assembly)"
            failed=1
            return
        fi
        objects+=("$tmpdir/$label.$prefix.o")
    done
    if ! "$gcc" "${flags[@]}" -DMEM_FREESTANDING -c tests/mem_runtime_shim.c -o "$tmpdir/$label.shim.o" ||
       ! "$gcc" "${flags[@]}" -c tests/platform/freestanding_start.c -o "$tmpdir/$label.start.o" ||
       ! gnu_helpers "$gcc" "$tmpdir/$label" "$soft" "${flags[@]}" ||
       ! "$gcc" "$@" -nostdlib -static -e _start "$tmpdir/$label.start.o" "$tmpdir/$label.shim.o" "${objects[@]}" "${helpers[@]}" \
            -o "$tmpdir/$label"; then
        echo "mem $label: FAILED (build)"
        failed=1
        return
    fi
    "$qemu" -cpu "$model" "$tmpdir/$label"
    report "$label" $?
}

# The host runs its own target and, on x86-64, i386 natively (tests/host_arch.sh).
# The lowering for accesses aligned to 4 and to 8 (no target needs them yet) runs on x86, where misaligned ones work,
# and is checked by the CPU where every access it makes is of at most that many bytes (EFLAGS.AC: the 486's are at
# most 4, x86-64's scalars at most 8).  The 386 has no vector unit: its accesses stop at 4 bytes below an alignment of 8.
# The i386 target defaults to the Pentium 4: the 386 (no BSWAP) and the 486 are named.
native_variants() {    # target cc-flags...
    local target=$1
    shift
    case "$target" in
        x86_64)
            native x86_64 x86_64 - "$@"
            native x86_64-haswell x86_64 haswell "$@"
            native x86_64-aligned4 x86_64/4 - "$@"
            native x86_64-aligned8 x86_64/8 - "$@" -DMEM_RUNTIME_ALIGNMENT_CHECK
            ;;
        i386)
            native i386 i386 i386 "$@"
            native i386-i486 i386 i486 "$@"
            native i386-pentium4 i386 - "$@"
            native i386-aligned4 i386/4 i486 "$@" -DMEM_RUNTIME_ALIGNMENT_CHECK
            native i386-aligned8 i386/8 - "$@"
            native i386-386-aligned8 i386/8 i386 "$@" -DMEM_RUNTIME_ALIGNMENT_CHECK
            ;;
        *) native "$target" "$target" - "$@" ;;
    esac
}
[ -n "$host_runtime_target" ] || echo "mem host: skipped (no ANVIL target for this host)"
while read -r target flags; do
    [ -n "$target" ] && native_variants "$target" $flags < /dev/null
done <<< "$(host_native_runtimes)"
emulated aarch64 aarch64 - - aarch64-linux-gnu aarch64 "$lld"
emulated ppc32 ppc32 - - powerpc-linux-gnu ppc "$lld"
emulated ppc32-g4 ppc32 g4 7400 powerpc-linux-gnu ppc "$lld"
# Big-endian words of 8 bytes under the alignment check of the loops.
emulated ppc64-aligned8 ppc64/8 - - powerpc64-linux-gnu ppc64 powerpc64-linux-gnu-ld -mabi=elfv1
# ld.lld does not link the ELFv1 ABI.
emulated ppc64 ppc64 - - powerpc64-linux-gnu ppc64 powerpc64-linux-gnu-ld -mabi=elfv1
emulated ppc64-power8 ppc64 power8 power8 powerpc64-linux-gnu ppc64 powerpc64-linux-gnu-ld -mabi=elfv1
emulated ppc64le ppc64le - - powerpc64le-linux-gnu ppc64le "$lld" -mabi=elfv2
emulated ppc64le-power9 ppc64le power9 power9 powerpc64le-linux-gnu ppc64le "$lld" -mabi=elfv2
emulated s390x s390x - - s390x-linux-gnu s390x "$lld"
# qemu-user (TCG) refuses its z13 models (facilities it does not emulate): the z13 vector facility is the newest
# CPU with the later vector enhancements off; the scalar facilities past the z13 stay on.
emulated s390x-z13 s390x z13 max,vxeh=off,vxeh2=off s390x-linux-gnu s390x "$lld" -march=z13
# Every m68k CPU model on qemu's model of it (gnu_m68k_model).
for cpu in "${gnu_m68k_models[@]}"; do
    gnu_m68k_model "$cpu"
    gnu_emulated "m68k-$cpu" m68k "$cpu" m68k-linux-gnu m68k "$qemu_model" "$soft_float" -mcpu="$cpu"
done
exit "$failed"
