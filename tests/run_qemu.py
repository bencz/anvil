#!/usr/bin/env python3
"""Execute MCC-built code for a Linux target under QEMU user mode: atomics (where
the target has a runtime variant), a vector kept across a call in a register
calls preserve (where qemu runs the target's vector unit), scalar variadic C ABI
interoperability with Clang, and with --corpus the MCC execution corpus and the
multi-file linkage program compared with Clang's build.

Requires a host ANVIL archive/MCC, Clang, a linker for the target (LLD, or the
GNU linker where LLD lacks the ABI or the target is checked with GNU binutils),
the target's Linux sysroot and its QEMU.  MCC's assembly goes through Clang's
assembler, or GNU as where the target names it (s390x: the GNU syntax printer
is checked with the real assembler; --assembler=clang takes Clang's instead).
Tools may live in the workspace; no binfmt registration is needed.
"""
import argparse
import json
import shlex
import shutil
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]

# MCC's -arch, Clang's target and ABI flags, the dynamic loader, the linker
# (LLD links no PowerPC64 ELFv1), QEMU, the atomics runtime's variants and the
# CPU of the vector-call test (none: qemu-ppc runs no VSX CPU) and the
# assembler of MCC's output (clang, or gnu: <triple>-as through Clang).
TARGETS = {
    "arm64": dict(mcc="arm64", target="aarch64-linux-gnu", flags=[], loader="/lib/ld-linux-aarch64.so.1", linker="lld",
                  qemu="qemu-aarch64-static", atomics=("arm64", "arm64-lse"), vector_call_cpu=None, assembler="clang"),
    "ppc32": dict(mcc="ppc32", target="powerpc-linux-gnu", flags=[], loader="/lib/ld.so.1", linker="lld", qemu="qemu-ppc-static",
                  atomics=(), vector_call_cpu=None, assembler="clang"),
    "ppc64": dict(mcc="ppc64", target="powerpc64-linux-gnu", flags=["-mabi=elfv1"], loader="/lib64/ld64.so.1",
                  linker="powerpc64-linux-gnu-ld", qemu="qemu-ppc64-static", atomics=(), vector_call_cpu="power8", assembler="clang"),
    "ppc64le": dict(mcc="ppc64le", target="powerpc64le-linux-gnu", flags=[], loader="/lib64/ld64.so.2", linker="lld",
                    qemu="qemu-ppc64le-static", atomics=(), vector_call_cpu="power8", assembler="clang"),
    "s390x": dict(mcc="s390x", target="s390x-linux-gnu", flags=[], loader="/lib/ld64.so.1", linker="s390x-linux-gnu-ld",
                  qemu="qemu-s390x-static", atomics=(), vector_call_cpu=None, assembler="gnu"),
    # Linux targets without an MCC backend yet (mcc=None): their rows are ready
    # for the backends, and the tools that run every target list them as skipped.
    "m68k": dict(mcc=None, target="m68k-linux-gnu", flags=[], loader="/lib/ld.so.1", linker="m68k-linux-gnu-ld",
                 qemu="qemu-m68k-static", atomics=(), vector_call_cpu=None, assembler="clang"),
    "riscv64": dict(mcc=None, target="riscv64-linux-gnu", flags=[], loader="/lib/ld-linux-riscv64-lp64d.so.1", linker="lld",
                    qemu="qemu-riscv64-static", atomics=(), vector_call_cpu=None, assembler="clang"),
}

# Architectures MCC compiles for.
SUPPORTED = sorted(name for name, target in TARGETS.items() if target["mcc"])
LEVELS = ("0", "g", "1", "2", "3")

# Corpus programs whose Clang build for the target is wrong, with the reason:
# their output (the same on every target) is compared with Clang's host build.
HOST_REFERENCE = {
    ("ppc32", "variadic_aggregates_c99"): "Clang's va_arg of an 8-aligned aggregate by reference misaligns its pointer slot (clang 23.1.8, tests/upstream/clang_ppc32_va_arg.c)",
}


def compiler_command(cc, arch, sysroot, triple="", cflags=""):
    """Clang for the architecture's Linux target and sysroot, with extra flags (`cflags`, one string)."""
    target = TARGETS[arch]
    return [cc, "--target=" + (triple or target["target"]), *target["flags"], "--sysroot=" + str(sysroot), *shlex.split(cflags)]


def link_command(cc, arch, sysroot, objects, binary, triple="", linker="", cflags=""):
    """Link objects (or sources) into a dynamically linked program for the target."""
    target = TARGETS[arch]
    linker = linker or target["linker"]
    runtime = Path(sysroot) / "lib"
    # The C compiler's support routines (64-bit conversions on 32-bit
    # targets): GCC's from the cross packages beside the sysroot.
    support = sorted(Path(sysroot).parent.glob("lib/gcc-cross/" + target["target"] + "/*/libgcc.a"))
    # Explicit CRT objects also support extracted Debian cross sysroots,
    # whose libc linker script refers to the original installation paths.
    return compiler_command(cc, arch, sysroot, triple, cflags) + [
        "-fuse-ld=lld" if linker == "lld" else "--ld-path=" + linker, "-nostdlib", "-no-pie",
        "-Wl,-dynamic-linker," + target["loader"],
        runtime / "crt1.o", runtime / "crti.o", *objects, runtime / "libm.so.6", runtime / "libc.so.6",
        runtime / "libc_nonshared.a", *support[-1:], runtime / "crtn.o", "-o", binary]


def mcc_command(mcc, arch, standard, level, sources, assembly, flags=()):
    """MCC compiling C sources, one program, to assembly for an architecture (TARGETS[...]["mcc"])."""
    return [mcc, "-arch=" + arch, "-std=" + standard, "-O" + level, "-I" + str(ROOT / "samples/mcc/includes"), *flags, *sources, "-o", assembly]


def qemu_command(qemu, sysroot, cpu=""):
    """The QEMU user-mode prefix that runs a program of the sysroot's target."""
    return [qemu, "-L", sysroot] + (["-cpu", cpu] if cpu else [])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", default="arm64", choices=SUPPORTED)
    parser.add_argument("--target", default="", help="Clang's --target (default: the architecture's Linux triple)")
    parser.add_argument("--linker", default="", help="Clang's linker: lld or a linker's path (default: per architecture)")
    parser.add_argument("--assembler", default="", choices=("", "clang", "gnu"),
                        help="Assembler of MCC's output: clang's, or GNU as for the target (default: per architecture)")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--host-cc", default="cc")
    parser.add_argument("--lib", type=Path, required=True)
    parser.add_argument("--mcc", type=Path, required=True)
    parser.add_argument("--sysroot", type=Path, required=True)
    parser.add_argument("--qemu", type=Path, default=None, help="QEMU user-mode binary (default: the architecture's on the path)")
    parser.add_argument("--out", type=Path, default=None, help="Logs and binaries (default: build/cross/<arch>)")
    parser.add_argument("--corpus", action="store_true", help="Also compare the complete MCC execution corpus against Clang under QEMU")
    parser.add_argument("--mcc-flags", default="", help="Extra MCC flags, e.g. -mcpu=neoverse-v2")
    parser.add_argument("--qemu-cpu", default="", help="QEMU's CPU, e.g. max,sve-default-vector-length=16")
    parser.add_argument("--cflags", default="",
                        help="Extra flags of Clang's builds, its assembly of MCC's output included, e.g. -march=z13 for MCC's -mcpu=z13")
    args = parser.parse_args()
    target = TARGETS[args.arch]
    args.qemu = args.qemu or Path(shutil.which(target["qemu"]) or target["qemu"])
    args.out = args.out or ROOT / "build/cross" / args.arch
    for name in ("lib", "mcc", "sysroot", "qemu", "out"):
        setattr(args, name, getattr(args, name).resolve())
    args.out.mkdir(parents=True, exist_ok=True)
    mcc_flags = shlex.split(args.mcc_flags)

    def qemu_for(cpu):
        return qemu_command(args.qemu, args.sysroot, cpu)

    qemu = qemu_for(args.qemu_cpu)
    results = []

    def run(name, stage, command):
        try:
            result = subprocess.run([str(part) for part in command], cwd=ROOT, capture_output=True, timeout=120)
            code = result.returncode
            output = result.stdout + result.stderr
        except subprocess.TimeoutExpired as error:
            code = 124
            output = (error.stdout or b"") + (error.stderr or b"") + b"\nTIMEOUT\n"
        except OSError as error:
            code = 127
            output = str(error).encode("utf-8")
        (args.out / (name + "_" + stage + ".log")).write_bytes(output)
        results.append(dict(name=name, stage=stage, exit=code))
        print(name, stage, code, flush=True)
        return code == 0

    compiler = compiler_command(args.cc, args.arch, args.sysroot, args.target, args.cflags)
    # Clang runs <triple>-as from the path for -fno-integrated-as.
    generated_as = ["-fno-integrated-as"] if (args.assembler or target["assembler"]) == "gnu" else []

    def link(name, objects, binary):
        return run(name, "link", link_command(args.cc, args.arch, args.sysroot, objects, binary, args.target, args.linker, args.cflags))

    def execute(name, binary):
        return run(name, "execute", qemu + [binary])

    # qemu refuses a CPU it cannot model before running anything: every
    # program would fail alike, and the corpus's reference with them.
    probe = args.out / "qemu_probe.c"
    probe.write_text("int main(void) { return 0; }\n", encoding="utf-8")
    if not link("qemu_probe", [probe], args.out / "qemu_probe") or not execute("qemu_probe", args.out / "qemu_probe"):
        print("qemu cannot run the target's programs (see qemu_probe_execute.log)", flush=True)
        return True

    generator = args.out / "atomic_codegen"
    if target["atomics"] and run("atomic_generator", "build", [args.host_cc, "-Iinclude", "tests/atomic_runtime_codegen.c", args.lib, "-o", generator]):
        for variant, opt in ((variant, opt) for variant in target["atomics"] for opt in ("0", "3")):
            name = "atomics_" + variant + "_O" + opt
            folder = args.out / name
            folder.mkdir(exist_ok=True)
            assembly = folder / "generated.s"
            binary = folder / "runtime"
            if not run(name, "codegen", [generator, assembly, folder / "atomic_cases.h", variant, opt]):
                continue
            objects = ["-I" + str(folder), "tests/atomic_runtime_shim.c", "tests/platform/posix/threads.c", assembly]
            if link(name, objects, binary):
                execute(name, binary)

    cpu = target["vector_call_cpu"]
    generator = args.out / "vector_call_codegen"
    if cpu and run("vector_call_generator", "build", [args.host_cc, "-Iinclude", "tests/vector_call_codegen.c", args.lib, "-lm", "-o", generator]):
        for opt in ("0", "2"):
            name = "vector_call_O" + opt
            assembly = args.out / (name + ".s")
            binary = args.out / name
            # The shim relies on -O0 (tests/vector_call_shim.c); f must keep its vector in v20.
            if not run(name, "codegen", [generator, assembly, args.arch, opt]):
                continue
            uses_v20 = "\tstxvd2x %vs52, " in assembly.read_text()
            results.append(dict(name=name, stage="uses_v20", exit=0 if uses_v20 else 1))
            print(name, "uses_v20", 0 if uses_v20 else 1, flush=True)
            if uses_v20 and link(name, ["-O0", "-mcpu=" + cpu, "tests/vector_call_shim.c", assembly], binary):
                run(name, "execute", qemu_for(args.qemu_cpu or cpu) + [binary])

    sources = ROOT / "tests/abi"
    native = {}
    for role in ("caller", "callee"):
        native[role] = args.out / (role + "_native.o")
        source = sources / ("scalar_variadic_" + role + ".c")
        if not run(role + "_native", "build", compiler + ["-O2", "-c", source, "-o", native[role]]):
            native[role] = None

    for opt in LEVELS:
        generated = {}
        for role in ("caller", "callee"):
            name = role + "_O" + opt
            source = sources / ("scalar_variadic_" + role + ".c")
            assembly = args.out / (name + ".s")
            generated[role] = args.out / (name + ".o")
            command = mcc_command(args.mcc, target["mcc"], "c99", opt, [source], assembly, mcc_flags)
            if not run(name, "codegen", command) or not run(name, "assemble", compiler + generated_as + ["-c", assembly, "-o", generated[role]]):
                generated[role] = None

        for direction in ("mcc-caller", "mcc-callee", "mcc-both"):
            caller = native["caller"] if direction == "mcc-callee" else generated["caller"]
            callee = native["callee"] if direction == "mcc-caller" else generated["callee"]
            if caller is None or callee is None:
                continue
            name = direction + "_O" + opt
            binary = args.out / name
            if link(name, [caller, callee], binary):
                execute(name, binary)

    def compare(stem, sources, standard):
        """MCC's build of `sources`, one program, against Clang's, at every optimization level."""
        name = "corpus_" + stem
        reference = args.out / (name + "_reference")
        host = (args.arch, stem) in HOST_REFERENCE
        if host:
            print(name, "reference built for the host:", HOST_REFERENCE[(args.arch, stem)], flush=True)
            built = run(name + "_reference", "build", [args.cc, "-w", "-std=" + standard, *sources, "-lm", "-o", reference])
        else:
            built = link(name + "_reference", ["-std=" + standard, *sources], reference)
        if not built:
            return
        try:
            expected = subprocess.run([str(part) for part in ([] if host else qemu) + [reference]], capture_output=True, timeout=30)
        except subprocess.TimeoutExpired:
            results.append(dict(name=name, stage="reference-timeout", exit=124))
            return

        for opt in LEVELS:
            test = name + "_O" + opt
            assembly = args.out / (test + ".s")
            binary = args.out / test
            command = mcc_command(args.mcc, target["mcc"], standard, opt, sources, assembly, mcc_flags)
            if not run(test, "codegen", command) or not link(test, generated_as + [assembly], binary):
                continue
            try:
                observed = subprocess.run([str(part) for part in qemu + [binary]], capture_output=True, timeout=30)
                equal = (observed.returncode, observed.stdout, observed.stderr) == (expected.returncode, expected.stdout, expected.stderr)
                output = observed.stdout + observed.stderr
            except subprocess.TimeoutExpired:
                equal = False
                output = b"TIMEOUT\n"
            (args.out / (test + "_compare.log")).write_bytes(output)
            (args.out / (name + "_reference.log")).write_bytes(expected.stdout + expected.stderr)
            results.append(dict(name=test, stage="compare", exit=0 if equal else 1))
            print(test, "compare", "PASS" if equal else "FAIL", flush=True)

    if args.corpus:
        for source in sorted((ROOT / "samples/mcc/tests/exec").glob("*.c")):
            standard = next((value for value in ("c89", "c11", "c23") if "_" + value in source.stem), "c99")
            if "_gnu" in source.stem:
                standard = "gnu99"
            compare(source.stem, [source], standard)
        # Linkage across the units of one compilation (samples/mcc/tests/run_multi_file_linkage.sh).
        units = ROOT / "samples/mcc/tests/multi_file_linkage"
        compare("multi_file_linkage", [units / (unit + ".c") for unit in ("first", "second", "third")], "c99")

    (args.out / "results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    failures = sum(result["exit"] != 0 for result in results)
    print("%d %s stages, %d failures" % (len(results), args.arch, failures))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
