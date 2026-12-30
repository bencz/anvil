#!/usr/bin/env python3
"""The three copies of the host conditions agree on every listed host.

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

# (triple, extra clang flags, the host's -arch name or "" for none).
HOSTS = [
    ("x86_64-linux-gnu", [], "x86_64"),
    ("i686-linux-gnu", [], "x86"),
    ("aarch64-linux-gnu", [], "arm64"),
    ("aarch64_be-linux-gnu", [], ""),
    ("arm64-apple-darwin", [], "arm64_macos"),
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
    header = '#include "%s"\nANVIL_TEST_HOST_NAME\n' % HEADER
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
        found = names[-1].strip('"') if names else "?"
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
    if checked == 0:
        print("Host conditions: clang preprocesses for none of the listed hosts")
        return 1
    print("Host conditions: %d hosts checked, the three copies %s" % (checked, "differ" if failed else "agree"))
    return failed


if __name__ == "__main__":
    sys.exit(main())
