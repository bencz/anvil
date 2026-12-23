# Sourced by the runtime scripts that build a freestanding program with a
# GNU cross compiler for a target clang has no back end for, and by
# tests/reference_cpu.sh for qemu's m68k models.

# The m68k CPU models the runtime scripts run on (GCC's and ANVIL's names).
gnu_m68k_models=(68000 68010 68020 68030 68040 68060 cpu32 5206 5208 5475)

# qemu's model of the m68k CPU `cpu` (into `qemu_model`; qemu has no CPU32,
# whose code the 68020 runs) and whether the CPU has no FPU (into
# `soft_float`: 1 for the 68000, 68010, CPU32, MCF5206 and MCF5208).
gnu_m68k_model() {  # cpu
    case "$1" in
        cpu32) qemu_model=m68020 ;;
        5475) qemu_model=cfv4e ;;
        *) qemu_model="m$1" ;;
    esac
    case "$1" in
        68000|68010|cpu32|5206|5208) soft_float=1 ;;
        *) soft_float=0 ;;
    esac
}

# The helper objects (into `helpers`): the run-time routines of
# bench/ir/qemu (libgcc's multilibs do not cover every CPU model), its
# floating-point routines too where `soft-float` is 1.
gnu_helpers() {     # gcc prefix soft-float gcc-flags...
    local gcc="$1" prefix="$2" soft="$3"
    shift 3
    helpers=("$prefix.rt.o")
    if [ "$soft" = 1 ]; then
        helpers+=("$prefix.softfloat.o")
        "$gcc" "$@" -DBENCH_SOFT_FLOAT -c bench/ir/qemu/rt.c -o "$prefix.rt.o" &&
            "$gcc" "$@" -c bench/ir/qemu/softfloat.c -o "$prefix.softfloat.o"
    else
        "$gcc" "$@" -c bench/ir/qemu/rt.c -o "$prefix.rt.o"
    fi
}
