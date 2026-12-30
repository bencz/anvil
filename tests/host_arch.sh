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
host_arch=""
host_runtime_target=""
for host_cc in cc gcc clang; do
    host_names=$(printf '#include "%s/platform/host_target.h"\nANVIL_TEST_HOST_NAME ANVIL_TEST_HOST_RUNTIME\n' "$host_arch_dir" |
                 "$host_cc" -E -P -x c - 2>/dev/null) || continue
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

# mcc_link_flags ARCH MCC_FLAGS: the host C compiler's flags that link
# MCC's code for ARCH compiled with MCC_FLAGS.  Without a relocation flag
# MCC's code for the host's target follows the host compiler's relocation
# model, and links with its defaults; static code (-fno-pic or -fno-pie
# last, or another target, as x86 on an x86-64 host) links as a
# position-dependent ELF executable, since a linker that makes
# position-independent executables refuses some of its references (ARM64's
# page-relative address of a shared library's data, i386's text
# relocations).  Mach-O and Windows programs need no flag.
mcc_link_flags() {
    case "$1" in
        arm64_macos|x86_64_windows) return ;;
    esac
    mcc_link_model=default
    for mcc_link_flag in $2; do
        case "$mcc_link_flag" in
            -fPIC|-fpic|-fPIE|-fpie) mcc_link_model=pic ;;
            -fno-pic|-fno-pie) mcc_link_model=static ;;
        esac
    done
    if [ "$mcc_link_model" = static ] || { [ "$mcc_link_model" = default ] && [ "$1" != "$host_arch" ]; }; then
        echo -no-pie
    fi
}
