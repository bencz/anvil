#!/usr/bin/env python3
"""Execute scalar variadic ABI interoperability on the native Windows/Linux host,
or on another Linux target (--arch, --target-cflags, --runner), e.g. s390x with
"--target-cflags=--target=s390x-linux-gnu --sysroot=DIR -static -fuse-ld=lld"
--runner=qemu-s390x-static."""
import argparse
import json
import os
import shlex
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]


def run(command, log):
    try:
        result = subprocess.run([str(part) for part in command], cwd=ROOT, capture_output=True, timeout=60)
        log.write_bytes(result.stdout + result.stderr)
        return result.returncode
    except subprocess.TimeoutExpired:
        log.write_text("TIMEOUT\n", encoding="utf-8")
        return 124


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--mcc", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--arch", help="MCC target (default: the host)")
    parser.add_argument("--target-cflags", default="", help="Clang flags for --arch: compile, assemble and link")
    parser.add_argument("--runner", default="", help="Program that runs a --arch binary (qemu-user)")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    # MCC's default target is the host it was built for.
    target = args.arch or subprocess.run([str(args.mcc.resolve()), "-dumpmachine"], capture_output=True, text=True).stdout.strip()
    if not target:
        parser.error("MCC has no target for this host: name one with --arch")
    target_flags = shlex.split(args.target_cflags)
    runner = shlex.split(args.runner)
    if os.name == "nt":
        link_flags = ["-Xlinker", "legacy_stdio_definitions.lib"]
    elif target_flags:
        link_flags = []
    else:
        # How MCC's code links (tests/host_arch.sh).
        link_flags = subprocess.run(["bash", "-c", '. tests/host_arch.sh && mcc_link_flags "$1" ""', "-", target], cwd=ROOT,
                                    capture_output=True, text=True, check=True).stdout.split()
    sources = ROOT / "tests/abi"
    native = {}
    results = []
    for role in ("caller", "callee"):
        native[role] = args.out / (role + "_native.o")
        code = run([args.cc, *target_flags, "-std=c99", "-O2", "-c", sources / ("scalar_variadic_" + role + ".c"), "-o", native[role]],
                   args.out / (role + "_native.log"))
        if code:
            return code

    for opt in ("0", "g", "1", "2", "3"):
        generated = {}
        for role in ("caller", "callee"):
            name = role + "_O" + opt
            assembly = args.out / (name + ".s")
            generated[role] = args.out / (name + ".o")
            code = run([args.mcc.resolve(), "-arch=" + target, "-std=c99", "-O" + opt, "-Isamples/mcc/includes",
                        sources / ("scalar_variadic_" + role + ".c"), "-o", assembly], args.out / (name + "_codegen.log"))
            if not code:
                code = run([args.cc, *target_flags, "-c", assembly, "-o", generated[role]], args.out / (name + "_assemble.log"))
            results.append(dict(name=name, stage="compile", exit=code))
            if code:
                generated[role] = None

        for direction in ("mcc-caller", "mcc-callee", "mcc-both"):
            caller = native["caller"] if direction == "mcc-callee" else generated["caller"]
            callee = native["callee"] if direction == "mcc-caller" else generated["callee"]
            name = direction + "_O" + opt
            binary = args.out / (name + (".exe" if os.name == "nt" else ".out"))
            code = 1
            if caller is not None and callee is not None:
                code = run([args.cc, *target_flags, *link_flags, caller, callee, "-o", binary], args.out / (name + "_link.log"))
                if not code:
                    code = run([*runner, binary.resolve()], args.out / (name + "_run.log"))
            results.append(dict(name=name, stage="execute", exit=code))
            print(name, code, flush=True)

    (args.out / "results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    failed = sum(result["exit"] != 0 for result in results)
    print("%d scalar variadic ABI stages, %d failures" % (len(results), failed))
    return bool(failed)


if __name__ == "__main__":
    raise SystemExit(main())
