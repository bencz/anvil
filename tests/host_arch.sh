# Sourced by the scripts that build and run code on the host: the host's
# target as ANVIL's tools name it, which targets the host runs, how MCC's
# code links there, and where the host keeps its LLVM tools.  POSIX sh; a
# script that sh runs sets host_arch_dir (this directory) first, as sh does
# not tell a sourced file where it is.
#
# The host is what tests/platform/host_target.h makes of the predefined
# macros of the host's C compiler (cc, else gcc or clang), the compiler that
# builds MCC and the tests: the scripts, the tests' C code and MCC's default
# target read one set of conditions.
#
# host_arch: MCC's, cobcy's and bench/ir/run.sh's name (-arch=, --arch=):
# x86_64, x86_64_windows, x86, arm64, arm64_macos, ppc64le, ppc64, ppc32,
# s390x or m68k.  host_runtime_target: the target name of the runtime
# generators (tests/target_name.h): x86_64, win64, i386, aarch64, ppc64le,
# ppc64, ppc32, s390x or m68k.  Each is empty on a host ANVIL has no such
# target for.
host_arch_dir=${host_arch_dir:-$(dirname "${BASH_SOURCE:-$0}")}
if [ ! -f "$host_arch_dir/platform/host_target.h" ]; then
    echo "tests/host_arch.sh: no platform/host_target.h under '$host_arch_dir' (sh callers set host_arch_dir)" >&2
fi
host_arch=""
host_runtime_target=""
for host_cc in cc gcc clang; do
    # The directory goes on the command line, where MSYS2 converts a POSIX path for a native compiler;
    # <> keeps the current directory's files (samples/smalltalk/tests/host_target.h) out of the search.
    host_names=$(printf '#include <host_target.h>\nANVIL_TEST_HOST_NAME ANVIL_TEST_HOST_RUNTIME\n' |
                 "$host_cc" -I"$host_arch_dir/platform" -E -P -x c - 2>/dev/null) || continue
    read -r host_arch host_runtime_target <<EOF_HOST_NAMES
$(echo "$host_names" | tr -d '"' | grep -v '^[[:space:]]*$' | tail -n 1)
EOF_HOST_NAMES
    break
done

# host_runs ARCH: succeeds when the host runs programs of ARCH (an -arch
# name) natively, and prints the host C compiler's flags that build them:
# none for the host's target, -m32 for x86 on an x86-64 host (the rule of
# run_i386 in tests/platform/posix/host.c).
host_runs() {
    if [ -n "$host_arch" ] && [ "$1" = "$host_arch" ]; then
        return 0
    fi
    if [ "$1" = x86 ] && [ "$host_arch" = x86_64 ]; then
        echo -m32
        return 0
    fi
    return 1
}

# host_native_runtimes: the runtime generators' targets (tests/target_name.h)
# the host runs natively, one per line, followed by the host C compiler's flags
# that build their programs: the host's own target, then i386 on an x86-64
# host (host_runs x86); nothing on a host ANVIL has no target for.
host_native_runtimes() {
    if [ -n "$host_runtime_target" ]; then
        echo "$host_runtime_target"
    fi
    if [ "$host_arch" != x86 ] && host_native_flags=$(host_runs x86); then
        echo "i386 $host_native_flags"
    fi
}

# llvm_tool NAME: the LLVM tool NAME (llvm-dwarfdump) on the path, else the
# one beside clang (clang -print-prog-name), where distributions that version
# their LLVM install it; nothing when neither has it.
llvm_tool() {
    if command -v "$1" >/dev/null 2>&1; then
        echo "$1"
        return
    fi
    llvm_tool_path=$(clang -print-prog-name="$1" 2>/dev/null)
    case "$llvm_tool_path" in
        /*) [ -x "$llvm_tool_path" ] && echo "$llvm_tool_path" ;;
    esac
}

# static_link_flags ARCH: the host C compiler's flags that link static
# (position-dependent) code for ARCH, the default of code ANVIL's API
# generates on the ELF targets: a position-dependent executable, since a
# linker that makes position-independent ones refuses some of its references
# (ARM64's page-relative address of a shared library's data, i386's text
# relocations, s390x's calls to and addresses of a shared library's
# symbols); Mach-O and Windows programs need no flag.
# tests/platform/posix/host.c's run_x86 links with the same rule.
static_link_flags() {
    case "$1" in
        arm64_macos|x86_64_windows) ;;
        *) echo -no-pie ;;
    esac
}

# mcc_link_flags MCC MCC_FLAGS: the host C compiler's flags that link the
# code MCC compiles with MCC_FLAGS (-arch= included).  MCC reports its
# relocation model (-print-reloc-model): the host's target takes the one of
# the compiler MCC was built with where the backend has it, so it links with
# that compiler's defaults (the harnesses link with the host's compiler,
# which makes the same kind of executable on the systems they run on);
# static code links with static_link_flags.
mcc_link_flags() {
    mcc_link_model=$("$1" $2 -print-reloc-model 2> /dev/null) || return 0
    if [ "$mcc_link_model" = static ]; then
        static_link_flags "$("$1" $2 -print-arch 2> /dev/null)"
    fi
}
