#!/usr/bin/env python3
"""Execute MCC-built code for a Linux target under QEMU user mode: atomics (where
the target has a runtime variant), a vector kept across a call in a register
calls preserve (where qemu runs the target's vector unit), scalar variadic C ABI
interoperability with the reference C compiler, and with --corpus the MCC
execution corpus and the multi-file linkage program compared with the reference
compiler's build.

Requires a host ANVIL archive/MCC, the reference compiler (Clang, or the GCC
cross compiler a row names for a target Clang lacks), a linker for the target
(LLD, the GNU linker where LLD lacks the ABI or the target is checked with GNU
binutils, or the GCC driver's own), the target's Linux sysroot and its QEMU.
MCC's assembly goes through Clang's assembler, or GNU as where the target names
it (s390x: the GNU syntax printer is checked with the real assembler;
--assembler=clang takes Clang's instead; a GCC row's driver runs GNU as).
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
# (LLD links no PowerPC64 ELFv1; empty: the compiler driver's own), QEMU, the
# atomics runtime's variants, the CPU of the vector-call test (none: qemu-ppc
# runs no VSX CPU; m68k has no vector unit) and the assembler of MCC's output
# (clang, or gnu: <triple>-as through Clang).  `atomics_flags`, the compiler
# flags of an atomics variant: the CPU model it assembles for (Clang's
# oldest z/Architecture model is the z10, its default).  `cc` names a GCC cross compiler
# as the reference where Clang lacks the target (it takes no --target);
# `mcc_flags`, MCC's flags for the CPU the reference compiles for.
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
                  qemu="qemu-s390x-static", atomics=("s390x-z900", "s390x-z10", "s390x-z196", "s390x-zec12"), vector_call_cpu=None, assembler="gnu",
                  atomics_flags={"s390x-z10": ["-march=z10"], "s390x-z196": ["-march=z196"], "s390x-zec12": ["-march=zEC12"]}),
    # GCC's 68881 code (its default, the 68020) evaluates in extended
    # precision (FLT_EVAL_METHOD 2); its 68040 code rounds every operation,
    # as ANVIL's does on every model, and QEMU's default CPU runs both.  The
    # sysroot's glibc and libgcc are 68020 hard-float code (their floating
    # routines return in fp0), so code for a CPU without an FPU runs on
    # QEMU's default CPU with the soft-float routines of bench/ir.
    "m68k": dict(mcc="m68k", target="m68k-linux-gnu", flags=["-mcpu=68040"], loader="/lib/ld.so.1", linker="", qemu="qemu-m68k-static",
                 atomics=(), vector_call_cpu=None, assembler="", cc="m68k-linux-gnu-gcc", mcc_flags=["-mcpu=68040"]),
    # Linux targets without an MCC backend yet (mcc=None): their rows are ready
    # for the backends, and the tools that run every target list them as skipped.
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


def reference_cpu(arch, name):
    """ANVIL's CPU name `name` split as ANVIL reads it (its model and any feature changes), the reference compiler's
    flags for the model and whether the CPU has no FPU, as bench/ir/run.sh names them (tests/reference_cpu.sh)."""
    script = ('source "$1" && cpu_model_base "$3" && reference_cpu "$2" "$model_base" && '
              'printf "%s\\n" "$model_base" "$soft_float" ${CPU_CFLAGS[@]+"${CPU_CFLAGS[@]}"}')
    result = subprocess.run(["bash", "-c", script, "reference_cpu", str(ROOT / "tests/reference_cpu.sh"), arch, name],
                            capture_output=True, text=True)
    lines = result.stdout.split()
    if result.returncode != 0 or len(lines) < 2:
        raise SystemExit("tests/reference_cpu.sh failed (exit %d): %s" % (result.returncode, result.stderr.strip() or "no output"))
    return lines[0], lines[2:], lines[1] == "1"


def compiler_command(cc, arch, sysroot, triple="", cflags=""):
    """The reference compiler for the architecture's Linux target and sysroot, with extra flags (`cflags`, one string):
    `cc`, else the GCC cross driver the row names, which takes no --target and looks for the headers of an extracted
    Debian cross sysroot (include/, not usr/include/) only when told, else Clang."""
    target = TARGETS[arch]
    gnu_driver = "cc" in target and not cc
    selected = ["-isystem", str(Path(sysroot) / "include")] if gnu_driver else ["--target=" + (triple or target["target"])]
    return [cc or target.get("cc", "clang"), *selected, *target["flags"], "--sysroot=" + str(sysroot), *shlex.split(cflags)]


def link_command(cc, arch, sysroot, objects, binary, triple="", linker="", cflags=""):
    """Link objects (or sources) into a dynamically linked program for the target."""
    target = TARGETS[arch]
    linker = linker or target["linker"]
    runtime = Path(sysroot) / "lib"
    # The C compiler's support routines (64-bit conversions on 32-bit
    # targets): GCC's from the cross packages beside the sysroot.
    support = sorted(Path(sysroot).parent.glob("lib/gcc-cross/" + target["target"] + "/*/libgcc.a"))
    # Explicit CRT objects also support extracted Debian cross sysroots,
    # whose libc linker script refers to the original installation paths;
    # crt1.o is the start file of a position-dependent executable (-no-pie).
    return compiler_command(cc, arch, sysroot, triple, cflags) + [
        *([] if not linker else ["-fuse-ld=lld" if linker == "lld" else "--ld-path=" + linker]), "-nostdlib", "-no-pie",
        "-Wl,-dynamic-linker," + target["loader"],
        runtime / "crt1.o", runtime / "crti.o", *objects, runtime / "libm.so.6", runtime / "libc.so.6",
        runtime / "libc_nonshared.a", *support[-1:], runtime / "crtn.o", "-o", binary]


def mcc_command(mcc, arch, standard, level, sources, assembly, flags=()):
    """MCC compiling C sources, one program, to assembly for an architecture (TARGETS[...]["mcc"])."""
    return [mcc, "-arch=" + arch, "-std=" + standard, "-O" + level, "-I" + str(ROOT / "samples/mcc/includes"), *flags, *sources, "-o", assembly]


def exec_standard(stem):
    """The -std= of a test of samples/mcc/tests/exec, from its name (the rule of run_exec_tests.sh: the first mark found)."""
    return next((std for mark, std in (("_c89", "c89"), ("_c11", "c11"), ("_c23", "c23"), ("_gnu", "gnu99")) if mark in stem), "c99")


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
    parser.add_argument("--cc", default="", help="The reference compiler (default: the row's GCC, or clang)")
    parser.add_argument("--host-cc", default="cc")
    parser.add_argument("--lib", type=Path, required=True)
    parser.add_argument("--mcc", type=Path, required=True)
    parser.add_argument("--sysroot", type=Path, required=True)
    parser.add_argument("--qemu", type=Path, default=None, help="QEMU user-mode binary (default: the architecture's on the path)")
    parser.add_argument("--out", type=Path, default=None, help="Logs and binaries (default: build/cross/<arch>)")
    parser.add_argument("--corpus", action="store_true", help="Also compare the complete MCC execution corpus against the reference compiler's under QEMU")
    parser.add_argument("--mcc-flags", default="", help="Extra MCC flags, e.g. -mcpu=neoverse-v2")
    parser.add_argument("--cpu", default="",
                        help="ANVIL's CPU model for MCC (-mcpu=, which --mcc-flags then may not give) and, as tests/reference_cpu.sh "
                             "names it, for the reference compiler, e.g. 68000 or zec12; a CPU without an FPU links bench/ir's "
                             "soft-float routines into every program. QEMU's CPU stays --qemu-cpu's")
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
    # The row's CPU for MCC too (`mcc_flags`), before --mcc-flags, whose -mcpu wins.
    mcc_flags = target.get("mcc_flags", []) + shlex.split(args.mcc_flags)
    soft_float = False
    if args.cpu:
        if any(flag.startswith("-mcpu=") for flag in shlex.split(args.mcc_flags)):
            parser.error("--cpu and an -mcpu in --mcc-flags both name MCC's CPU")
        model, cpu_cflags, soft_float = reference_cpu(args.arch, args.cpu)
        if model != args.cpu:
            parser.error("--cpu takes a model without feature changes (" + args.cpu[len(model):] + ")")
        mcc_flags.append("-mcpu=" + args.cpu)
        args.cflags = " ".join([args.cflags, *cpu_cflags]).strip()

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

    helpers = []
    if soft_float:
        helpers.append(args.out / "softfloat.o")
        if not run("softfloat", "build", compiler + ["-O2", "-c", ROOT / "bench/ir/qemu/softfloat.c", "-o", helpers[0]]):
            return 1

    def link(name, objects, binary):
        return run(name, "link", link_command(args.cc, args.arch, args.sysroot, [*objects, *helpers], binary, args.target, args.linker, args.cflags))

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
            flags = target.get("atomics_flags", {}).get(variant, [])
            objects = [*generated_as, *flags, "-I" + str(folder), "tests/atomic_runtime_shim.c", "tests/platform/posix/threads.c", assembly]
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
            built = run(name + "_reference", "build", [args.cc or "clang", "-w", "-std=" + standard, *sources, "-lm", "-o", reference])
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
            compare(source.stem, [source], exec_standard(source.stem))
        # Linkage across the units of one compilation (samples/mcc/tests/run_multi_file_linkage.sh).
        units = ROOT / "samples/mcc/tests/multi_file_linkage"
        compare("multi_file_linkage", [units / (unit + ".c") for unit in ("first", "second", "third")], "c99")

    (args.out / "results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    failures = sum(result["exit"] != 0 for result in results)
    print("%d %s stages, %d failures" % (len(results), args.arch, failures))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
