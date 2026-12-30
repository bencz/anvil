# Sourced by the scripts that build and run code on the host: the host's
# architecture as ANVIL's tools name it, for the runs that mean "the native
# target", and where the host keeps its LLVM tools.  POSIX sh.
#
# host_arch: MCC's, cobcy's and bench/ir/run.sh's name (-arch=, --arch=):
# x86_64, x86_64_windows, x86, arm64, arm64_macos, ppc64le, ppc64, ppc32,
# s390x or m68k.  host_runtime_target: the target name of the runtime
# generators (tests/target_name.h): x86_64, win64, i386, aarch64, ppc64le,
# ppc64, ppc32, s390x or m68k.  Each is empty on a host ANVIL has no such target for.
host_arch=""
host_runtime_target=""
case "$(uname -s)/$(uname -m)" in
    Darwin/arm64) host_arch=arm64_macos ;;
    Darwin/*) ;;
    MINGW*/x86_64|MSYS*/x86_64|CYGWIN*/x86_64) host_arch=x86_64_windows; host_runtime_target=win64 ;;
    */x86_64|*/amd64) host_arch=x86_64; host_runtime_target=x86_64 ;;
    */i386|*/i486|*/i586|*/i686) host_arch=x86; host_runtime_target=i386 ;;
    */aarch64|*/arm64) host_arch=arm64; host_runtime_target=aarch64 ;;
    */ppc64le) host_arch=ppc64le; host_runtime_target=ppc64le ;;
    */ppc64) host_arch=ppc64; host_runtime_target=ppc64 ;;
    */ppc) host_arch=ppc32; host_runtime_target=ppc32 ;;
    */s390x) host_arch=s390x; host_runtime_target=s390x ;;
    */m68k) host_arch=m68k; host_runtime_target=m68k ;;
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
