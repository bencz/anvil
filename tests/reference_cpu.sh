# Sourced by bench/ir/run.sh and run by tests/run_qemu.py: ANVIL's CPU model
# names as the reference compiler (clang, or GCC for m68k) and qemu-user
# spell them.

source "$(dirname "${BASH_SOURCE[0]}")/gnu_helpers.sh"

# The model part of ANVIL's CPU name `name` (into `model_base`), the rest
# its feature changes ("+avx512vl+nosse4a"): as anvil_ctx_set_cpu_by_name
# reads it, the longest part ending at a '+' that names a model, so the
# models whose name holds a '+' (power4+ and power5+ in
# src/core/cpu_table.c) are not split.
cpu_model_base() {  # name
    case "$1" in
        power4+|power4++*|power5+|power5++*) model_base="${1:0:7}" ;;
        *) model_base="${1%%+*}" ;;
    esac
}

# The reference compiler's flags for ANVIL's model `model` of `arch` (into
# the array `CPU_CFLAGS`), qemu's model (into `qemu_model`, empty: qemu's
# default) and whether the CPU has no FPU (into `soft_float`).
reference_cpu() {  # arch model
    local name
    CPU_CFLAGS=()
    qemu_model=""
    soft_float=0
    case "$1" in
        x86_64|x86)
            case "$2" in
                pentium-pro) name=pentiumpro ;;
                k10) name=amdfam10 ;;
                bulldozer) name=bdver1 ;;
                piledriver) name=bdver2 ;;
                zen) name=znver1 ;;
                zen[2-5]) name="znver${2#zen}" ;;
                icelake) name=icelake-client ;;
                *) name="$2" ;;
            esac
            CPU_CFLAGS=(-march="$name") ;;
        arm64)
            case "$2" in
                armv*) CPU_CFLAGS=(-march="$2") ;;
                *) CPU_CFLAGS=(-mcpu="$2") ;;
            esac
            case "$2" in
                cortex-a53|cortex-a55|cortex-a57|cortex-a72|cortex-a76|cortex-a710|neoverse-n1|neoverse-n2|neoverse-v1) qemu_model="$2" ;;
                *) qemu_model="max,sve-default-vector-length=16" ;;
            esac ;;
        ppc64|ppc64le|ppc32)
            case "$2" in
                g4e) name=g4+; qemu_model=7450 ;;
                g4) name=g4; qemu_model=7400 ;;
                g3) name=g3; qemu_model=750 ;;
                970fx|970mp) name=970; qemu_model="$2" ;;
                power4|power4+|power5) name=power4; qemu_model=power5+ ;;
                power5+) name=power5x; qemu_model=power5+ ;;
                # Neither clang nor qemu has the 476: the reference is generic, run on qemu's default CPU.
                476fp) name="" ;;
                440fp) name=440fp; qemu_model=440epx ;;
                e6500) name=e5500; CPU_CFLAGS=(-maltivec); qemu_model=e6500 ;;  # clang has no e6500
                *) name="$2"; qemu_model="$2" ;;
            esac
            if [ -n "$name" ]; then CPU_CFLAGS=(-mcpu="$name" ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"}); fi ;;
        s390x)
            case "$2" in
                zec12) name=zEC12 ;;
                # clang knows no model before the z10: the reference is its default (z10).
                z900|z990|z9) name="" ;;
                *) name="$2" ;;
            esac
            if [ -n "$name" ]; then CPU_CFLAGS=(-march="$name"); fi ;;
        m68k)
            CPU_CFLAGS=(-mcpu="$2")
            gnu_m68k_model "$2" ;;
    esac
}
