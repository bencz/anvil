#!/usr/bin/env bash
set -euo pipefail

source "$(dirname "${BASH_SOURCE[0]}")/host_arch.sh"
source "$(dirname "${BASH_SOURCE[0]}")/gnu_helpers.sh"
tmpdir="$(mktemp -d /tmp/anvil-fcmp-i1.XXXXXX)"
trap 'rm -rf "$tmpdir"' EXIT

# The host's target (tests/host_arch.sh), with the host's C compiler.
cc_bin="${CC:-cc}"
if ! command -v "$cc_bin" >/dev/null 2>&1; then
    echo "Native FCMP/i1 execution conformance skipped (C compiler unavailable)"
elif [ -z "$host_runtime_target" ]; then
    echo "Native FCMP/i1 execution conformance skipped (no ANVIL target for this host)"
else
    "${BUILD_DIR:-build}/tests/fcmp_i1_runtime_codegen" "$tmpdir/anvil_fcmp_i1.s" "$host_runtime_target"
    CCACHE_DISABLE=1 "$cc_bin" -O2 $(static_link_flags "$host_arch") tests/fcmp_i1_runtime_shim.c \
        "$tmpdir/anvil_fcmp_i1.s" -lm -o "$tmpdir/fcmp_i1"
    "$tmpdir/fcmp_i1"
fi

# Every m68k CPU model, through GCC and qemu-user on qemu's model of it
# (gnu_m68k_model), freestanding with gnu_helpers' run-time helpers.
gcc=m68k-linux-gnu-gcc
qemu=qemu-m68k-static
command -v "$qemu" >/dev/null 2>&1 || qemu=qemu-m68k
if ! command -v "$gcc" >/dev/null 2>&1 || ! command -v "$qemu" >/dev/null 2>&1; then
    echo "m68k FCMP/i1 execution conformance skipped ($gcc or qemu-m68k unavailable)"
    exit 0
fi
for model in "${gnu_m68k_models[@]}"; do
    gnu_m68k_model "$model"
    flags=(-mcpu="$model" -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic)
    "${BUILD_DIR:-build}/tests/fcmp_i1_runtime_codegen" "$tmpdir/m68k.s" "m68k-$model"
    "$gcc" "${flags[@]}" -DFCMP_I1_FREESTANDING -c tests/fcmp_i1_runtime_shim.c -o "$tmpdir/shim.o"
    "$gcc" "${flags[@]}" -c tests/platform/freestanding_start.c -o "$tmpdir/start.o"
    gnu_helpers "$gcc" "$tmpdir/m68k" "$soft_float" "${flags[@]}"
    "$gcc" -mcpu="$model" -nostdlib -static -e _start "$tmpdir/m68k.s" "$tmpdir/shim.o" "$tmpdir/start.o" "${helpers[@]}" -o "$tmpdir/m68k"
    if ! "$qemu" -cpu "$qemu_model" "$tmpdir/m68k"; then
        echo "m68k $model FCMP/i1 execution conformance FAILED"
        exit 1
    fi
    echo "m68k $model FCMP/i1 execution conformance passed"
done
