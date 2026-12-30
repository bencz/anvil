#!/usr/bin/env bash
# Benchmark kernels built with the ANVIL API against clang compiling the
# same algorithms in C.  Each kernel and its reference are linked with the
# same driver (compiled by the reference compiler), so only the kernel code
# differs; neither is inlined into the driver.  The references build with
# -fno-builtin: a loop the compiler would replace by a C library call
# (strlen, memset) measures that library, not code generation.
#
# The host's architecture (tests/host_arch.sh, the default --arch) runs on
# the host and reports milliseconds, and so does x86 on an x86-64 host
# (host_runs).
# The others of arm64, ppc64, ppc64le, ppc32, s390x (z/Architecture under
# the Linux ELF ABI) and m68k run under qemu-user (freestanding, qemu/) on
# reduced workloads (BENCH_SMALL) and report dynamic instruction counts.  m68k compares with
# GCC (m68k-linux-gnu-gcc; clang has no m68k target) for the --cpu model
# (68020 by default), which also builds the driver and the run-time
# objects; a model without an FPU links the soft-float routines
# (qemu/softfloat.c).  Without --cpu, ANVIL targets the CPU the reference
# compiler assumes by default.
# --cpu=NAME[+feature|+nofeature...] (ANVIL's names) also sets the reference
# compiler's CPU (-march on x86 and s390x, -mcpu elsewhere, -march for the ARM64
# levels, each model as tests/reference_cpu.sh names it, which
# tests/run_qemu.py --cpu shares; features as -m<feature>/-mno-<feature>, on ARM64 in -mcpu) and
# qemu's -cpu (the same model where qemu has it, else one that executes
# its instructions: max with 128-bit SVE on ARM64).  --qemu-cpu=NAME
# overrides qemu's CPU, --ref-cflags=FLAGS adds flags to the reference's
# compilation, and --runner=CMD runs each program through CMD (on x86 for
# instance an emulator for a CPU the host lacks; under qemu, in place of
# the qemu-user command, so it must take qemu's tracing options for the
# counts).  --insns makes the programs that run on the host report the
# user-mode instructions they execute (perf stat), which a busy machine
# does not disturb.
#
# --intrinsics takes a kernel's reference from ref/intrinsics/ where one is
# there: the kernel written with the reference compiler's intrinsics for
# the target's instructions (each file falls back to the plain reference
# where the target or CPU lacks them), the best C a programmer writes.
#
# --asm=DIR keeps both compilers' assembly of each kernel, side by side
# (DIR/<arch>/<kernel>.clang.s and .anvil.s), for reading the differences.
#
# --check builds and runs each program once and compares their outputs,
# measuring nothing (a functional check, for a machine that must not be
# timed); it prints the generator's flags first.  --gen=PATH takes the
# kernels' generator built elsewhere (make bench-ir builds it in build/).
#
# Usage: bench/ir/run.sh [--arch=x86_64|x86|arm64|ppc64|ppc64le|ppc32|s390x|m68k (default: the host's)] [--cpu=NAME] [--qemu-cpu=NAME]
#                        [--ref-cflags=FLAGS] [--runner=CMD] [--opt=-O2] [--runs=3] [--cc=clang] [--asm=DIR] [--insns] [--intrinsics] [--check]
#                        [--gen=PATH] [kernel ...]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DIR="$ROOT/bench/ir"
# reference_cpu: the reference compiler's and qemu's names of ANVIL's model.
source "$ROOT/tests/reference_cpu.sh"
source "$ROOT/tests/host_arch.sh"
ARCH="$host_arch"; CPU=""; QEMU_CPU=""; REF_CFLAGS=""; RUNNER=""; OPT=-O2; RUNS=3; CC=""; ASM_DIR=""; HOST_INSNS=0; INTRINSICS=0; CHECK=0; GEN=""; KERNELS=()
for arg in "$@"; do
    case "$arg" in
        --arch=*) ARCH="${arg#--arch=}" ;;
        --cpu=*) CPU="${arg#--cpu=}" ;;
        --qemu-cpu=*) QEMU_CPU="${arg#--qemu-cpu=}" ;;
        --ref-cflags=*) REF_CFLAGS="${arg#--ref-cflags=}" ;;
        --runner=*) RUNNER="${arg#--runner=}" ;;
        --opt=*) OPT="${arg#--opt=}" ;;
        --runs=*) RUNS="${arg#--runs=}" ;;
        --cc=*) CC="${arg#--cc=}" ;;
        --asm=*) ASM_DIR="${arg#--asm=}" ;;
        --insns) HOST_INSNS=1 ;;
        --intrinsics) INTRINSICS=1 ;;
        --check) CHECK=1 ;;
        --gen=*) GEN="${arg#--gen=}" ;;
        -h|--help) awk 'NR > 1 && !/^#/ { exit } NR > 1' "$0"; exit 0 ;;
        *) KERNELS+=("$arg") ;;
    esac
done
MODE=time; QEMU=""; LD=""; DEFAULT_CPU=""; UNRUNNABLE=""; SOFT_FLOAT=0; SOFT_FLOAT_OBJ=""
case "$ARCH" in
    x86_64) TARGET_CFLAGS="" ;;
    x86) TARGET_CFLAGS="-m32"; DEFAULT_CPU=pentium4 ;;  # ANVIL's default and clang -m32's features; named so the reference is tuned for it too
    arm64) MODE=count; TARGET_CFLAGS="--target=aarch64-linux-gnu"; QEMU=qemu-aarch64-static; LD=ld.lld ;;
    ppc64) MODE=count; TARGET_CFLAGS="--target=powerpc64-linux-gnu -mabi=elfv1"; QEMU=qemu-ppc64-static; LD=powerpc64-linux-gnu-ld ;;
    ppc64le) MODE=count; TARGET_CFLAGS="--target=powerpc64le-linux-gnu"; QEMU=qemu-ppc64le-static; LD=ld.lld ;;
    ppc32) MODE=count; TARGET_CFLAGS="--target=powerpc-linux-gnu"; QEMU=qemu-ppc-static; LD=ld.lld ;;
    s390x) MODE=count; TARGET_CFLAGS="--target=s390x-linux-gnu"; QEMU=qemu-s390x-static; LD=ld.lld; DEFAULT_CPU=z10  # clang's s390x default CPU
        UNRUNNABLE=decimal ;;  # qemu-user executes no packed-decimal arithmetic (AP, ZAP, CP)
    m68k) MODE=count; CC="${CC:-m68k-linux-gnu-gcc}"; TARGET_CFLAGS=""; DEFAULT_CPU=68020; QEMU=qemu-m68k-static; LD=m68k-linux-gnu-ld ;;
    ""|arm64_macos|x86_64_windows) echo "no Linux target of the kernels for this host${ARCH:+ ($ARCH)}: name one with --arch" >&2; exit 2 ;;
    *) echo "unknown --arch=$ARCH" >&2; exit 2 ;;
esac
# What the host runs (tests/host_arch.sh, host_runs) runs on the host,
# hosted, with the native compiler's defaults; x86 and x86-64 have no
# emulated form here.
if RUN_CFLAGS=$(host_runs "$ARCH"); then
    MODE=time; TARGET_CFLAGS="$RUN_CFLAGS"; QEMU=""; LD=""; UNRUNNABLE=""
elif [ "$MODE" = time ]; then
    echo "--arch=$ARCH does not run on this host (${host_arch:-no ANVIL target})" >&2; exit 2
fi
CC="${CC:-clang}"
if [ ${#KERNELS[@]} -eq 0 ]; then
    for k in fib crc32 sieve matmul strings qsort lexer hex bigprime cells rare decimal clamp saxpy dot8 dot16 tails fpmix fpconst bits edges \
             states threshold conditions blocks widesum poly bytesum find forward product hinted convert widen narrow minmax stride2 adjacent \
             factors lanes64 transpose countdown complex variadic byval blocks_inline structs idioms sort3 scaled tables sides ranges words \
             fpselect bitfield bytes pack sums; do
        [ "$k" = "$UNRUNNABLE" ] || KERNELS+=("$k")
    done
fi

# The reference compiler's and qemu's CPU for ANVIL's model MODEL with the
# feature changes FEATURES ("+avx512vl+nosse4a").  A feature the compiler
# has no option for is left out of the reference, with a note.
MODEL="${CPU:-$DEFAULT_CPU}"
cpu_model_base "$MODEL"
MODEL_BASE="$model_base"
FEATURES="${MODEL#"$MODEL_BASE"}"
CPU_CFLAGS=()
# Whether the reference compiler accepts the flags "$@".
compiler_takes() {
    "$CC" $TARGET_CFLAGS "$@" -Werror -E -x c /dev/null > /dev/null 2>&1
}
# Adds each feature change as the compiler spells it: -m<feature> and
# -mno-<feature>, or (ARM64) +feature appended to the -mcpu/-march flag.
feature_flags() {
    local f flag list
    IFS=+ read -ra list <<< "${FEATURES#+}"
    for f in ${list[@]+"${list[@]}"}; do
        if [ "$ARCH" = arm64 ]; then
            flag="${CPU_CFLAGS[0]}+$f"
            if compiler_takes "$flag"; then CPU_CFLAGS[0]="$flag"; continue; fi
        else
            case "$f" in
                no*) flag="-mno-${f#no}" ;;
                *) flag="-m$f" ;;
            esac
            if compiler_takes ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"} "$flag"; then CPU_CFLAGS+=("$flag"); continue; fi
        fi
        echo "note: $CC has no option for feature '$f'; the reference is built without it" >&2
    done
}
if [ -n "$MODEL" ]; then
    reference_cpu "$ARCH" "$MODEL_BASE"
    if [ "$ARCH" = m68k ]; then
        # Every object runs on the model: the CPU goes in TARGET_CFLAGS.
        TARGET_CFLAGS="$TARGET_CFLAGS ${CPU_CFLAGS[*]}"
        CPU_CFLAGS=()
        SOFT_FLOAT="$soft_float"
    fi
    feature_flags
fi
QEMU_CPU="${QEMU_CPU:-${qemu_model:-}}"
# The command that runs a program: the runner, qemu-user, or the host.
RUN=()
if [ -n "$RUNNER" ]; then
    read -ra RUN <<< "$RUNNER"
elif [ -n "$QEMU" ]; then
    RUN=("$QEMU")
    [ -n "$QEMU_CPU" ] && RUN+=(-cpu "$QEMU_CPU")
fi

if [ -z "$GEN" ]; then
    make -s -C "$ROOT" bench-ir >/dev/null
    GEN="$ROOT/build/bench_ir/anvil-bench-gen"
fi
WORK="$(mktemp -d /tmp/anvil-bench-ir.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT

best_ms() {
    local best=""
    for _ in $(seq "$RUNS"); do
        local start end ms
        start=$(date +%s%N); ${RUN[@]+"${RUN[@]}"} "$1" > /dev/null; end=$(date +%s%N)
        ms=$(( (end - start) / 1000000 ))
        if [ -z "$best" ] || [ "$ms" -lt "$best" ]; then best=$ms; fi
    done
    echo "$best"
}

# Instructions the program executes: under qemu one instruction per
# translation block, each block logged once per execution; on the host the
# user-mode instructions perf counts.
insns() {
    if [ -z "$QEMU" ]; then
        perf stat -x, -e instructions:u ${RUN[@]+"${RUN[@]}"} "$1" 2>&1 >/dev/null | awk -F, '/instructions/ { print $1 }'
        return
    fi
    "${RUN[@]}" -one-insn-per-tb -d exec,nochain -D /dev/stdout "$1" 2>/dev/null | grep -c '^Trace' || true
}

# Links driver + kernel objects into $1 (hosted, or freestanding under qemu).
link() {
    local out=$1; shift
    if [ "$MODE" = time ]; then
        "$CC" $TARGET_CFLAGS ${LINK_FLAGS[@]+"${LINK_FLAGS[@]}"} "$@" "$WORK/decimal_runtime.o" -lm -o "$out"
    else
        "$LD" -static -e _start -o "$out" "$WORK/start.o" "$@" "$WORK/printf.o" "$WORK/rt.o" "$WORK/mem.o" "$WORK/decimal_runtime.o" $SOFT_FLOAT_OBJ
    fi
}

DRIVER_FLAGS=(-O2 -w)
read -ra EXTRA_REF_FLAGS <<< "$REF_CFLAGS"
REF_FLAGS=("$OPT" -fno-builtin -w ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"} ${EXTRA_REF_FLAGS[@]+"${EXTRA_REF_FLAGS[@]}"})
if [ "$MODE" = count ]; then
    FREESTANDING=(-ffreestanding -fno-builtin -fno-stack-protector)
    RT_FLAGS=""
    if [ "$SOFT_FLOAT" = 1 ]; then
        RT_FLAGS=-DBENCH_SOFT_FLOAT
        SOFT_FLOAT_OBJ="$WORK/softfloat.o"
        "$CC" $TARGET_CFLAGS -O2 "${FREESTANDING[@]}" -c "$DIR/qemu/softfloat.c" -o "$SOFT_FLOAT_OBJ"
    fi
    for f in printf rt mem; do "$CC" $TARGET_CFLAGS -O1 "${FREESTANDING[@]}" $RT_FLAGS -c "$DIR/qemu/$f.c" -o "$WORK/$f.o"; done
    "$CC" $TARGET_CFLAGS -c "$DIR/qemu/start_$ARCH.s" -o "$WORK/start.o"
    DRIVER_FLAGS+=("${FREESTANDING[@]}" -DBENCH_SMALL)
    REF_FLAGS+=(-ffreestanding)
fi

# ANVIL's decimal routines, which the decimal kernel and its reference call (runtime/anvil_decimal.c).
"$CC" $TARGET_CFLAGS -O2 -Wall -Wextra ${FREESTANDING[@]+"${FREESTANDING[@]}"} -c "$ROOT/runtime/anvil_decimal.c" -o "$WORK/decimal_runtime.o"

GEN_FLAGS=(--arch="$ARCH" "$OPT")
[ -n "$MODEL" ] && GEN_FLAGS+=(--cpu="$MODEL")
# The kernels take the reference's relocation model, position-independent
# when the reference compiler predefines __PIE__, where ANVIL has that form
# for the target; where the kernels stay position dependent the reference
# is too (-fno-pie), and both link as static code (static_link_flags).
LINK_FLAGS=()
ref_macros=$("$CC" $TARGET_CFLAGS "${REF_FLAGS[@]}" -dM -E -x c /dev/null 2> /dev/null || true)
case "$ref_macros" in
    *"#define __PIE__ "*|*"#define __pie__ "*) GEN_FLAGS+=(--pie); REF_PIE=1 ;;
    *) REF_PIE=0 ;;
esac
if ! KERNEL_MODEL=$("$GEN" "${KERNELS[0]}" /dev/null "${GEN_FLAGS[@]}" --print-reloc-model); then
    echo "anvil-bench-gen failed for kernel ${KERNELS[0]} on --arch=$ARCH" >&2; exit 2
fi
if [ "$KERNEL_MODEL" = static ]; then
    if [ "$REF_PIE" = 1 ]; then
        echo "note: ANVIL has no position-independent code for $ARCH: the reference is built with -fno-pie" >&2
        REF_FLAGS+=(-fno-pie)
    fi
    if [ "$MODE" = time ]; then
        read -r -a LINK_FLAGS <<< "$(static_link_flags "$ARCH")"
    fi
fi
REPORT=$MODE
[ "$HOST_INSNS" = 1 ] && REPORT=count
[ "$CHECK" = 1 ] && REPORT=check
if [ "$REPORT" = check ]; then
    echo "kernels: anvil-bench-gen KERNEL OUT.s ${GEN_FLAGS[*]}"
    printf "%-13s %s\n" kernel output
elif [ "$REPORT" = time ]; then
    printf "%-13s %10s %10s %7s\n" kernel "$CC(ms)" "anvil(ms)" ratio
else
    printf "%-13s %12s %12s %7s\n" kernel "$CC(insns)" "anvil(insns)" ratio
fi
status=0
for k in "${KERNELS[@]}"; do
    ref_source="$DIR/ref/$k.c"
    [ "$INTRINSICS" = 1 ] && [ -f "$DIR/ref/intrinsics/$k.c" ] && ref_source="$DIR/ref/intrinsics/$k.c"
    "$CC" $TARGET_CFLAGS "${DRIVER_FLAGS[@]}" -c "$DIR/driver/$k.c" -o "$WORK/$k.driver.o"
    "$CC" $TARGET_CFLAGS "${REF_FLAGS[@]}" -c "$ref_source" -o "$WORK/$k.ref.o"
    link "$WORK/$k.ref" "$WORK/$k.driver.o" "$WORK/$k.ref.o"
    "$GEN" "$k" "$WORK/$k.s" "${GEN_FLAGS[@]}"
    "$CC" $TARGET_CFLAGS ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"} -c "$WORK/$k.s" -o "$WORK/$k.anvil.o"
    link "$WORK/$k.anvil" "$WORK/$k.driver.o" "$WORK/$k.anvil.o"
    if [ -n "$ASM_DIR" ]; then
        mkdir -p "$ASM_DIR/$ARCH"
        "$CC" $TARGET_CFLAGS "${REF_FLAGS[@]}" -S -o "$ASM_DIR/$ARCH/$k.clang.s" "$ref_source"
        cp "$WORK/$k.s" "$ASM_DIR/$ARCH/$k.anvil.s"
    fi
    expected=$(${RUN[@]+"${RUN[@]}"} "$WORK/$k.ref"); got=$(${RUN[@]+"${RUN[@]}"} "$WORK/$k.anvil")
    if [ "$expected" != "$got" ]; then
        echo "$k: OUTPUT DIFFERS: '$got' (expected '$expected')"
        status=1
        continue
    fi
    if [ "$REPORT" = check ]; then
        printf "%-13s %s\n" "$k" "the same as the reference's"
    elif [ "$REPORT" = time ]; then
        ref=$(best_ms "$WORK/$k.ref"); anvil=$(best_ms "$WORK/$k.anvil")
        printf "%-13s %10s %10s %7s\n" "$k" "$ref" "$anvil" "$(awk -v a="$anvil" -v r="$ref" 'BEGIN { printf "%.2fx", r ? a / r : 0 }')"
    else
        ref=$(insns "$WORK/$k.ref"); anvil=$(insns "$WORK/$k.anvil")
        printf "%-13s %12s %12s %7s\n" "$k" "$ref" "$anvil" "$(awk -v a="$anvil" -v r="$ref" 'BEGIN { printf "%.2fx", r ? a / r : 0 }')"
    fi
done
exit $status
