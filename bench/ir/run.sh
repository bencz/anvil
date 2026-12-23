#!/usr/bin/env bash
# Benchmark kernels built with the ANVIL API against clang compiling the
# same algorithms in C.  Each kernel and its reference are linked with the
# same driver (compiled by the reference compiler), so only the kernel code
# differs; neither is inlined into the driver.  The references build with
# -fno-builtin: a loop the compiler would replace by a C library call
# (strlen, memset) measures that library, not code generation.
#
# x86_64 and x86 run on the host and report milliseconds.  arm64, ppc64,
# ppc64le, ppc32 and s390x (z/Architecture under the Linux ELF ABI) run
# under qemu-user (freestanding, qemu/) on reduced workloads (BENCH_SMALL)
# and report dynamic instruction counts.  Without --cpu, ANVIL targets the
# CPU the reference compiler assumes by default.
# --cpu=NAME[+feature|+nofeature...] (ANVIL's names) also sets the reference
# compiler's CPU (-march on x86 and s390x, -mcpu elsewhere, -march for the ARM64
# levels; features as -m<feature>/-mno-<feature>, on ARM64 in -mcpu) and
# qemu's -cpu (the same model where qemu has it, else one that executes
# its instructions: max with 128-bit SVE on ARM64).  --qemu-cpu=NAME
# overrides qemu's CPU, --ref-cflags=FLAGS adds flags to the reference's
# compilation, and --runner=CMD runs each program through CMD (on x86 for
# instance an emulator for a CPU the host lacks; under qemu, in place of
# the qemu-user command, so it must take qemu's tracing options for the
# counts).  --insns makes x86_64 and x86 report the
# user-mode instructions they execute (perf stat), which a busy machine
# does not disturb.
#
# --asm=DIR keeps both compilers' assembly of each kernel, side by side
# (DIR/<arch>/<kernel>.clang.s and .anvil.s), for reading the differences.
#
# Usage: bench/ir/run.sh [--arch=x86_64|x86|arm64|ppc64|ppc64le|ppc32|s390x] [--cpu=NAME] [--qemu-cpu=NAME] [--ref-cflags=FLAGS] [--runner=CMD]
#                        [--opt=-O2] [--runs=3] [--cc=clang] [--asm=DIR] [--insns] [kernel ...]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DIR="$ROOT/bench/ir"
ARCH=x86_64; CPU=""; QEMU_CPU=""; REF_CFLAGS=""; RUNNER=""; OPT=-O2; RUNS=3; CC=clang; ASM_DIR=""; HOST_INSNS=0; KERNELS=()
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
        -h|--help) sed -n '2,31p' "$0"; exit 0 ;;
        *) KERNELS+=("$arg") ;;
    esac
done
MODE=time; QEMU=""; LD=""; DEFAULT_CPU=""; UNRUNNABLE=""
case "$ARCH" in
    x86_64) TARGET_CFLAGS="" ;;
    x86) TARGET_CFLAGS="-m32"; DEFAULT_CPU=pentium4 ;;  # ANVIL's default and clang -m32's features; named so the reference is tuned for it too
    arm64) MODE=count; TARGET_CFLAGS="--target=aarch64-linux-gnu"; QEMU=qemu-aarch64-static; LD=ld.lld ;;
    ppc64) MODE=count; TARGET_CFLAGS="--target=powerpc64-linux-gnu -mabi=elfv1"; QEMU=qemu-ppc64-static; LD=powerpc64-linux-gnu-ld ;;
    ppc64le) MODE=count; TARGET_CFLAGS="--target=powerpc64le-linux-gnu"; QEMU=qemu-ppc64le-static; LD=ld.lld ;;
    ppc32) MODE=count; TARGET_CFLAGS="--target=powerpc-linux-gnu"; QEMU=qemu-ppc-static; LD=ld.lld ;;
    s390x) MODE=count; TARGET_CFLAGS="--target=s390x-linux-gnu"; QEMU=qemu-s390x-static; LD=ld.lld; DEFAULT_CPU=z10  # clang's s390x default CPU
        UNRUNNABLE=decimal ;;  # qemu-user executes no packed-decimal arithmetic (AP, ZAP, CP)
    *) echo "unknown --arch=$ARCH" >&2; exit 2 ;;
esac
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
MODEL_BASE="${MODEL%%+*}"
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
    case "$ARCH" in
        x86_64|x86)
            case "$MODEL_BASE" in
                pentium-pro) name=pentiumpro ;;
                k10) name=amdfam10 ;;
                bulldozer) name=bdver1 ;;
                piledriver) name=bdver2 ;;
                zen) name=znver1 ;;
                zen[2-5]) name="znver${MODEL_BASE#zen}" ;;
                icelake) name=icelake-client ;;
                *) name="$MODEL_BASE" ;;
            esac
            CPU_CFLAGS=(-march="$name") ;;
        arm64)
            case "$MODEL_BASE" in
                armv*) CPU_CFLAGS=(-march="$MODEL_BASE") ;;
                *) CPU_CFLAGS=(-mcpu="$MODEL_BASE") ;;
            esac
            case "$MODEL_BASE" in
                cortex-a53|cortex-a55|cortex-a57|cortex-a72|cortex-a76|cortex-a710|neoverse-n1|neoverse-n2|neoverse-v1) qemu_model="$MODEL_BASE" ;;
                *) qemu_model="max,sve-default-vector-length=16" ;;
            esac ;;
        ppc64|ppc64le|ppc32)
            case "$MODEL_BASE" in
                g4e) name=g4+; qemu_model=7450 ;;
                g4) name=g4; qemu_model=7400 ;;
                g3) name=g3; qemu_model=750 ;;
                970fx|970mp) name=970; qemu_model="$MODEL_BASE" ;;
                power4|power4+|power5) name=power4; qemu_model=power5+ ;;
                power5+) name=power5x; qemu_model=power5+ ;;
                # Neither clang nor qemu has the 476: the reference is generic, run on qemu's default CPU.
                476fp) name=""; qemu_model="" ;;
                440fp) name=440fp; qemu_model=440epx ;;
                e6500) name=e5500; CPU_CFLAGS=(-maltivec); qemu_model=e6500 ;;  # clang has no e6500
                *) name="$MODEL_BASE"; qemu_model="$MODEL_BASE" ;;
            esac
            [ -n "$name" ] && CPU_CFLAGS=(-mcpu="$name" ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"}) ;;
        s390x)
            case "$MODEL_BASE" in
                zec12) name=zEC12 ;;
                # clang knows no model before the z10: the reference is its default (z10).
                z900|z990|z9) name="" ;;
                *) name="$MODEL_BASE" ;;
            esac
            [ -n "$name" ] && CPU_CFLAGS=(-march="$name") ;;
    esac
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

make -s -C "$ROOT" bench-ir >/dev/null
GEN="$ROOT/build/bench_ir/anvil-bench-gen"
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
        "$CC" $TARGET_CFLAGS "$@" "$WORK/decimal_runtime.o" -lm -o "$out"
    else
        "$LD" -static -e _start -o "$out" "$WORK/start.o" "$@" "$WORK/printf.o" "$WORK/rt.o" "$WORK/mem.o" "$WORK/decimal_runtime.o"
    fi
}

DRIVER_FLAGS=(-O2 -w)
read -ra EXTRA_REF_FLAGS <<< "$REF_CFLAGS"
REF_FLAGS=("$OPT" -fno-builtin -w ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"} ${EXTRA_REF_FLAGS[@]+"${EXTRA_REF_FLAGS[@]}"})
if [ "$MODE" = count ]; then
    FREESTANDING=(-ffreestanding -fno-builtin -fno-stack-protector)
    for f in printf rt mem; do "$CC" $TARGET_CFLAGS -O1 "${FREESTANDING[@]}" -c "$DIR/qemu/$f.c" -o "$WORK/$f.o"; done
    "$CC" $TARGET_CFLAGS -c "$DIR/qemu/start_$ARCH.s" -o "$WORK/start.o"
    DRIVER_FLAGS+=("${FREESTANDING[@]}" -DBENCH_SMALL)
    REF_FLAGS+=(-ffreestanding)
fi

# ANVIL's decimal routines, which the decimal kernel and its reference call (runtime/anvil_decimal.c).
"$CC" $TARGET_CFLAGS -O2 -Wall -Wextra ${FREESTANDING[@]+"${FREESTANDING[@]}"} -c "$ROOT/runtime/anvil_decimal.c" -o "$WORK/decimal_runtime.o"

GEN_FLAGS=(--arch="$ARCH" "$OPT")
[ -n "$MODEL" ] && GEN_FLAGS+=(--cpu="$MODEL")
REPORT=$MODE
[ "$HOST_INSNS" = 1 ] && REPORT=count
if [ "$REPORT" = time ]; then
    printf "%-13s %10s %10s %7s\n" kernel "$CC(ms)" "anvil(ms)" ratio
else
    printf "%-13s %12s %12s %7s\n" kernel "$CC(insns)" "anvil(insns)" ratio
fi
status=0
for k in "${KERNELS[@]}"; do
    "$CC" $TARGET_CFLAGS "${DRIVER_FLAGS[@]}" -c "$DIR/driver/$k.c" -o "$WORK/$k.driver.o"
    "$CC" $TARGET_CFLAGS "${REF_FLAGS[@]}" -c "$DIR/ref/$k.c" -o "$WORK/$k.ref.o"
    link "$WORK/$k.ref" "$WORK/$k.driver.o" "$WORK/$k.ref.o"
    "$GEN" "$k" "$WORK/$k.s" "${GEN_FLAGS[@]}"
    "$CC" $TARGET_CFLAGS ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"} -c "$WORK/$k.s" -o "$WORK/$k.anvil.o"
    link "$WORK/$k.anvil" "$WORK/$k.driver.o" "$WORK/$k.anvil.o"
    if [ -n "$ASM_DIR" ]; then
        mkdir -p "$ASM_DIR/$ARCH"
        "$CC" $TARGET_CFLAGS "${REF_FLAGS[@]}" -S -o "$ASM_DIR/$ARCH/$k.clang.s" "$DIR/ref/$k.c"
        cp "$WORK/$k.s" "$ASM_DIR/$ARCH/$k.anvil.s"
    fi
    expected=$(${RUN[@]+"${RUN[@]}"} "$WORK/$k.ref"); got=$(${RUN[@]+"${RUN[@]}"} "$WORK/$k.anvil")
    if [ "$expected" != "$got" ]; then
        echo "$k: OUTPUT DIFFERS: '$got' (expected '$expected')"
        status=1
        continue
    fi
    if [ "$REPORT" = time ]; then
        ref=$(best_ms "$WORK/$k.ref"); anvil=$(best_ms "$WORK/$k.anvil")
        printf "%-13s %10s %10s %7s\n" "$k" "$ref" "$anvil" "$(awk -v a="$anvil" -v r="$ref" 'BEGIN { printf "%.2fx", r ? a / r : 0 }')"
    else
        ref=$(insns "$WORK/$k.ref"); anvil=$(insns "$WORK/$k.anvil")
        printf "%-13s %12s %12s %7s\n" "$k" "$ref" "$anvil" "$(awk -v a="$anvil" -v r="$ref" 'BEGIN { printf "%.2fx", r ? a / r : 0 }')"
    fi
done
exit $status
