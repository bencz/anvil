#!/usr/bin/env python3
"""The three copies of the host conditions agree on every listed host.

host_target.h's runtime name, anvil_arch_t constant and ANVIL_TEST_HOST_<X>
macro (which tests/platform/posix/host.c and the Smalltalk tests key on) are
checked against its -arch name as well.

tests/platform/host_target.h (the tests and tests/host_arch.sh), MCC's
src/platform/posix/host.c and windows/host.c, and cobcy's host_target() in
src/main.c each name the host's target from the predefined macros of the
compiler that builds them (the samples include no test header).  Each copy's
chain is preprocessed with clang --target=TRIPLE for every host below and
must give the expected target; cobcy has no form for macOS and Linux s390x
programs.  A triple clang has no target for is skipped, saying so; AArch64
ILP32 is not listed, as clang gives aarch64-linux-gnu_ilp32 the LP64 macros."""
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / "tests/platform/host_target.h"
MCC_POSIX = ROOT / "samples/mcc/src/platform/posix/host.c"
MCC_WINDOWS = ROOT / "samples/mcc/src/platform/windows/host.c"
COBCY = ROOT / "samples/cobcy/src/main.c"
COBCY_NONE = {"arm64_macos", "s390x"}

# What host_target.h gives for each -arch name: the runtime generators' name,
# the anvil_arch_t constant and the ANVIL_TEST_HOST_<target> macro (none for
# the non-ELF hosts).
HEADER_NAMES = {
    "x86_64": ("x86_64", "ANVIL_ARCH_X86_64", "ANVIL_TEST_HOST_X86_64"),
    "x86": ("i386", "ANVIL_ARCH_X86", "ANVIL_TEST_HOST_X86"),
    "arm64": ("aarch64", "ANVIL_ARCH_ARM64", "ANVIL_TEST_HOST_ARM64"),
    "arm64_macos": ("", "ANVIL_ARCH_ARM64", None),
    "x86_64_windows": ("win64", "ANVIL_ARCH_X86_64", None),
    "ppc64le": ("ppc64le", "ANVIL_ARCH_PPC64LE", "ANVIL_TEST_HOST_PPC64LE"),
    "ppc64": ("ppc64", "ANVIL_ARCH_PPC64", "ANVIL_TEST_HOST_PPC64"),
    "ppc32": ("ppc32", "ANVIL_ARCH_PPC32", "ANVIL_TEST_HOST_PPC32"),
    "s390x": ("s390x", "ANVIL_ARCH_ZARCH", "ANVIL_TEST_HOST_S390X"),
    "m68k": ("m68k", "ANVIL_ARCH_M68K", "ANVIL_TEST_HOST_M68K"),
    "": ("", "ANVIL_ARCH_NONE", None),
}

# (triple, extra clang flags, the host's -arch name or "" for none).
HOSTS = [
    ("x86_64-linux-gnu", [], "x86_64"),
    ("i686-linux-gnu", [], "x86"),
    ("aarch64-linux-gnu", [], "arm64"),
    ("aarch64_be-linux-gnu", [], ""),
    ("arm64-apple-darwin", [], "arm64_macos"),
    ("arm64-apple-ios", [], ""),
    ("arm64_32-apple-watchos", [], ""),
    ("x86_64-apple-darwin", [], ""),
    ("powerpc64le-linux-gnu", [], "ppc64le"),
    ("powerpc64-linux-gnu", ["-mabi=elfv1"], "ppc64"),
    ("powerpc64-linux-gnu", ["-mabi=elfv2"], ""),
    ("powerpc-linux-gnu", [], "ppc32"),
    ("powerpcle-linux-gnu", [], ""),
    ("s390x-linux-gnu", [], "s390x"),
    ("m68k-linux-gnu", [], "m68k"),
    ("x86_64-w64-mingw32", [], "x86_64_windows"),
    ("i686-w64-mingw32", [], ""),
    ("x86_64-linux-gnux32", [], ""),
    ("x86_64-unknown-freebsd", [], ""),
]


def chain(path, start):
    """The #if chain of `path` from the first line matching `start` to its #endif."""
    lines = path.read_text().splitlines()
    first = next(i for i, line in enumerate(lines) if re.match(start, line))
    last = next(i for i in range(first, len(lines)) if lines[i].startswith("#endif"))
    return "\n".join(lines[first:last + 1]) + "\n"


def preprocess(triple, flags, text):
    """The non-blank lines clang's preprocessor makes of `text` for `triple`, or None when it fails."""
    result = subprocess.run(["clang", "--target=" + triple, *flags, "-E", "-P", "-x", "c", "-"], input=text,
                            capture_output=True, text=True)
    if result.returncode != 0:
        return None
    return [line.strip() for line in result.stdout.splitlines() if line.strip()]


def has_target(triple, flags):
    """Whether clang preprocesses for `triple` at all (an empty file, none of the copies)."""
    return preprocess(triple, flags, "") is not None


def main():
    if not shutil.which("clang"):
        print("[skip] host conditions: clang unavailable")
        return 0
    macros = sorted(set(re.findall(r"#define (ANVIL_TEST_HOST_[A-Z0-9_]+) 1", HEADER.read_text())))
    header = '#include "%s"\nANVIL_TEST_HOST_NAME ANVIL_TEST_HOST_RUNTIME ANVIL_TEST_HOST_ARCH\n' % HEADER
    header += "".join("#ifdef %s\ndefined_%s\n#endif\n" % (macro, macro) for macro in macros)
    mcc_posix = chain(MCC_POSIX, r"#if defined") + "HOST_TARGET\n"
    mcc_windows = chain(MCC_WINDOWS, r"#if defined") + "HOST_TARGET\n"
    cobcy = chain(COBCY, r"#if defined\(_WIN32\)")
    failed = 0
    checked = 0
    for triple, flags, expected in HOSTS:
        label = " ".join([triple, *flags])
        if not has_target(triple, flags):
            print("[skip] host conditions for %s: clang has no such target" % label)
            continue
        names = preprocess(triple, flags, header)
        windows = preprocess(triple, flags, "_WIN32\n") != ["_WIN32"]
        mcc = preprocess(triple, flags, mcc_windows if windows else mcc_posix)
        cob = preprocess(triple, flags, cobcy)
        values = next((line.split() for line in names or [] if line.startswith('"')), None)
        found = values[0].strip('"') if values and len(values) == 3 else "?"
        header_found = (values[1].strip('"'), values[2]) if values and len(values) == 3 else None
        defined = [line.removeprefix("defined_") for line in names or [] if line.startswith("defined_")]
        mcc_name = mcc[-1].removeprefix("MCC_ARCH_").lower() if mcc else "?"
        mcc_name = "" if mcc_name == "count" else mcc_name
        cob_match = re.search(r'return "([a-z0-9_]+)";', " ".join(cob or []))
        cob_name = cob_match.group(1) if cob_match else ("" if cob and "return NULL;" in " ".join(cob) else "?")
        cob_expected = "" if expected in COBCY_NONE else expected
        checked += 1
        if (found, mcc_name, cob_name) != (expected, expected, cob_expected):
            print("%s: host_target.h '%s', MCC '%s', cobcy '%s'; expected '%s' (cobcy '%s')" %
                  (label, found, mcc_name, cob_name, expected, cob_expected))
            failed = 1
        runtime, arch, macro = HEADER_NAMES[expected]
        if header_found != (runtime, arch) or defined != ([macro] if macro else []):
            print("%s: host_target.h runtime and architecture %s, macros %s; expected ('%s', '%s'), %s" %
                  (label, header_found, defined, runtime, arch, [macro] if macro else []))
            failed = 1
    if checked == 0:
        print("Host conditions: clang preprocesses for none of the listed hosts")
        return 1
    print("Host conditions: %d hosts checked, the three copies %s" % (checked, "differ" if failed else "agree"))
    return failed


if __name__ == "__main__":
    sys.exit(main())
