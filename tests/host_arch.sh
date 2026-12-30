# Sourced by the scripts that build and run code on the host: the host's
# target as ANVIL's tools name it, for the runs that mean "the native
# target", and where the host keeps its LLVM tools.  POSIX sh.
#
# The host is the target of the host's C compiler (cc -dumpmachine, else gcc
# or clang), the compiler that builds MCC and the tests, so on Linux, macOS
# and Windows the scripts agree with the predefined macros MCC's default
# target and tests/platform/host.h read (a 32-bit system on a 64-bit kernel
# is the 32-bit target).
#
# host_arch: MCC's, cobcy's and bench/ir/run.sh's name (-arch=, --arch=):
# x86_64, x86_64_windows, x86, arm64, arm64_macos, ppc64le, ppc64, ppc32,
# s390x or m68k.  host_runtime_target: the target name of the runtime
# generators (tests/target_name.h): x86_64, win64, i386, aarch64, ppc64le,
# ppc64, ppc32, s390x or m68k.  Each is empty on a host ANVIL has no such target for.
host_arch=""
host_runtime_target=""
host_triple=""
for host_cc in cc gcc clang; do
    host_triple=$("$host_cc" -dumpmachine 2>/dev/null) && [ -n "$host_triple" ] && break
done
case "$host_triple" in
    arm64-apple-darwin*|aarch64-apple-darwin*) host_arch=arm64_macos ;;
    x86_64-*-mingw*|x86_64-*-windows*|x86_64-*-cygwin*) host_arch=x86_64_windows; host_runtime_target=win64 ;;
    x86_64-*linux*) host_arch=x86_64; host_runtime_target=x86_64 ;;
    i?86-*linux*) host_arch=x86; host_runtime_target=i386 ;;
    aarch64-*linux*) host_arch=arm64; host_runtime_target=aarch64 ;;
    powerpc64le-*linux*) host_arch=ppc64le; host_runtime_target=ppc64le ;;
    powerpc64-*linux*) host_arch=ppc64; host_runtime_target=ppc64 ;;
    powerpc-*linux*) host_arch=ppc32; host_runtime_target=ppc32 ;;
    s390x-*linux*) host_arch=s390x; host_runtime_target=s390x ;;
    m68k-*linux*) host_arch=m68k; host_runtime_target=m68k ;;
esac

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

# mcc_link_flags ARCH MCC_FLAGS: the C compiler's flags that link MCC's code
# for ARCH compiled with MCC_FLAGS.  MCC's code is static unless -fPIC or
# -fPIE is given (the last of its relocation flags counts), and a linker that makes a position-independent executable
# by default refuses some of its references (ARM64's page-relative address
# of a shared library's data), so an ELF program links as a
# position-dependent executable; Mach-O and Windows programs are position
# independent whatever the code.
mcc_link_flags() {
    case "$1" in
        arm64_macos|x86_64_windows) return ;;
    esac
    mcc_link_pic=0
    for mcc_link_flag in $2; do
        case "$mcc_link_flag" in
            -fPIC|-fpic|-fPIE|-fpie) mcc_link_pic=1 ;;
            -fno-pic|-fno-pie) mcc_link_pic=0 ;;
        esac
    done
    [ "$mcc_link_pic" = 1 ] || echo -no-pie
}
