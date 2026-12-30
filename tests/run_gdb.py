#!/usr/bin/env python3
"""Source-level debugging of MCC's -g code in GDB: tests/debug/gdb_program.c,
built at -O0, stopped by a breakpoint on the line marked BREAK.  GDB must name
that line, show the parameters, a local, a structure through a pointer and a
global by name, give the backtrace with the caller's line, show the caller's
local, and step to the next line.  tests/debug/gdb_optimized.c, built at -O1,
stopped the same way: GDB must show a local whose address escapes (kept in
memory) and the globals.

The host's architecture (MCC's default target, the default --arch) runs on the
host, and so does x86 on an x86-64 host (with the host C compiler's -m32); the
others of tests/run_qemu.py's targets run under QEMU user mode (linked against
--sysroot), which GDB reaches through QEMU's GDB stub: the GDB used must read
every architecture.
"""
import argparse
import re
import shutil
import socket
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_qemu  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
PROGRAM = ROOT / "tests/debug/gdb_program.c"
OPTIMIZED = ROOT / "tests/debug/gdb_optimized.c"


def host_flags(native, arch):
    """The host C compiler's flags that build `arch` for the host (whose target is `native`), or None when the host
    does not run it."""
    if arch == native:
        return []
    if arch == "x86" and native == "x86_64":
        return ["-m32"]
    return None


def marked_line(text, mark):
    return next(number for number, line in enumerate(text.splitlines(), 1) if "/* " + mark + " */" in line)


def expectations(text):
    """What GDB prints for the commands of `commands`, in order."""
    stop = marked_line(text, "BREAK")
    caller = marked_line(text, "CALLER")
    weigh = r"weigh \(at=0x[0-9a-f]+, factor=2\) at \S*gdb_program\.c:%d" % stop
    return [
        ("the breakpoint stops on its line", r"^Breakpoint 1, " + weigh + "$"),
        ("a local", r"^\$1 = 13$"),
        ("a structure through a parameter", r"^\$2 = \{x = 4, y = 5\}$"),
        ("a global", r"^\$3 = 3$"),
        ("an enumeration by its constant", r"^\$4 = LIGHT$"),
        ("a union's member", r"^\$5 = 16909060$"),
        ("an array", r"^\$6 = \{7, 8, 9\}$"),
        ("a qualified array type", r"^type = const int \[3\]$"),
        ("a pointer to a function", r"^type = int \(\*\)\(const struct point \*, int\)$"),
        ("a union type", r"^type = union both \{$"),
        ("a record completed after its first use", r"^type = struct later \{$"),
        ("its member", r"^ +int value;$"),
        ("the frame", r"^#0 +" + weigh + "$"),
        ("the caller and its line", r"^#1 +0x[0-9a-f]+ in main \(\) at \S*gdb_program\.c:%d$" % caller),
        ("the caller's local", r"^\$7 = \{x = 4, y = 5\}$"),
        ("the next line", r"^%d\t" % (stop + 1)),
    ]


def commands(text, start):
    return ["break gdb_program.c:%d" % marked_line(text, "BREAK"), start, "print total", "print *at", "print scale", "print tint", "print pair.whole", "print limits",
            "ptype limits", "ptype judge", "ptype pair", "ptype pending", "backtrace", "up", "print origin", "down", "next"]


def optimized_expectations(text):
    stop = marked_line(text, "BREAK")
    return [
        ("-O1: the breakpoint stops on its line", r"^Breakpoint 1, main \(\) at \S*gdb_optimized\.c:%d$" % stop),
        ("-O1: a local kept in memory", r"^\$1 = \{a = 5, b = 10\}$"),
        ("-O1: a global", r"^\$2 = 5$"),
        ("-O1: a global structure", r"^\$3 = \{a = 1, b = 2\}$"),
    ]


def optimized_commands(text, start):
    return ["break gdb_optimized.c:%d" % marked_line(text, "BREAK"), start, "print kept", "print counter", "print limits"]


def free_port():
    with socket.socket() as probe:
        probe.bind(("localhost", 0))
        return probe.getsockname()[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", default=None, help="MCC's target (default: MCC's, the host's)")
    parser.add_argument("--mcc", type=Path, default=ROOT / "samples/mcc/mcc")
    parser.add_argument("--gdb", default="gdb")
    parser.add_argument("--host-cc", default="cc")
    parser.add_argument("--cc", default="clang", help="Clang, which links the QEMU targets")
    parser.add_argument("--target", default="", help="Clang's --target (default: the architecture's Linux triple)")
    parser.add_argument("--linker", default="", help="Clang's linker: lld or a linker's path (default: per architecture)")
    parser.add_argument("--sysroot", type=Path, default=None, help="The QEMU targets' C library (as tests/run_qemu.py takes it)")
    parser.add_argument("--qemu", type=Path, default=None, help="QEMU user-mode binary (default: the architecture's on the path)")
    parser.add_argument("--out", type=Path, default=None, help="The program, its build and GDB's log (default: build/gdb/<arch>)")
    args = parser.parse_args()
    # The build runs in the output directory.
    args.mcc = args.mcc.resolve()
    native = subprocess.run([str(args.mcc), "-dumpmachine"], capture_output=True, text=True).stdout.strip()
    args.arch = args.arch or native
    if not args.arch:
        parser.error("MCC has no target for this host: name one with --arch")
    args.host_flags = host_flags(native, args.arch)
    args.sysroot = args.sysroot.resolve() if args.sysroot else None
    args.out = (args.out or ROOT / "build/gdb" / args.arch).resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    target = None if args.host_flags is not None else run_qemu.TARGETS.get(args.arch)
    if args.host_flags is None and target is None:
        parser.error("this host runs no " + args.arch + " program, natively or under tests/run_qemu.py's QEMU targets")
    if target and args.sysroot is None:
        parser.error("--sysroot is required for " + args.arch)
    failures = 0
    for program, level, session_commands, session_expectations in ((PROGRAM, "-O0", commands, expectations),
                                                                   (OPTIMIZED, "-O1", optimized_commands, optimized_expectations)):
        failures += debug_session(args, target, program, level, session_commands, session_expectations)
    print("%s: %s (%s)" % (args.arch, "FAIL" if failures else "PASS", args.out))
    return bool(failures)


def debug_session(args, target, program, level, session_commands, session_expectations):
    """Builds `program` at `level` with -g, runs `session_commands` in GDB
    and counts the `session_expectations` GDB's output does not meet."""
    source = args.out / program.name
    shutil.copyfile(program, source)
    assembly = args.out / (program.stem + ".s")
    binary = args.out / program.stem
    mcc_arch = target["mcc"] if target else args.arch
    build = [[args.mcc, "-arch=" + mcc_arch, "-std=c11", level, "-g", "-I" + str(ROOT / "samples/mcc/includes"), source.name, "-o", assembly]]
    if target:
        build.append(run_qemu.link_command(args.cc, args.arch, args.sysroot, [assembly], binary, args.target, args.linker))
    else:
        # How MCC's code links (tests/host_arch.sh).
        link_flags = subprocess.run(["bash", "-c", '. tests/host_arch.sh && mcc_link_flags "$1" ""', "-", mcc_arch], cwd=ROOT,
                                    capture_output=True, text=True, check=True).stdout.split()
        build.append([args.host_cc, *args.host_flags, *link_flags, assembly, "-o", binary])
    for command in build:
        result = subprocess.run([str(part) for part in command], cwd=args.out, capture_output=True, text=True)
        if result.returncode:
            print(result.stdout + result.stderr)
            print("%s: %s: build failed" % (args.arch, program.name))
            return 1

    text = source.read_text()
    gdb = [args.gdb, "-nx", "-batch", "-ex", "set pagination off", "-ex", "set confirm off"]
    qemu = None
    if target:
        port = free_port()
        emulator = args.qemu or Path(shutil.which(target["qemu"]) or target["qemu"])
        qemu = subprocess.Popen([str(emulator), "-L", str(args.sysroot), "-g", str(port), str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        gdb += ["-ex", "set sysroot " + str(args.sysroot), "-ex", "target remote localhost:%d" % port]
        steps = session_commands(text, "continue")
    else:
        steps = session_commands(text, "run")
    for step in steps + ["kill"]:
        gdb += ["-ex", step]
    try:
        session = subprocess.run(gdb + [str(binary)], cwd=args.out, capture_output=True, text=True, timeout=120)
        log = session.stdout + session.stderr
    except subprocess.TimeoutExpired as error:
        log = (error.stdout or "") + (error.stderr or "") + "\nTIMEOUT\n"
    finally:
        if qemu:
            qemu.kill()
            qemu.wait()
    (args.out / (program.stem + ".gdb.log")).write_text(log)

    lines = log.splitlines()
    failures = 0
    at = 0
    for what, pattern in session_expectations(text):
        found = next((index for index in range(at, len(lines)) if re.search(pattern, lines[index])), None)
        if found is None:
            print("FAIL %s: %s (no line matches %s; %s)" % (args.arch, what, pattern, args.out / (program.stem + ".gdb.log")))
            failures += 1
        else:
            at = found + 1
    return failures


if __name__ == "__main__":
    raise SystemExit(main())
