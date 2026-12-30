#!/usr/bin/env python3
"""Seed-driven differential fuzzing of MCC with csmith programs.

  run      For each seed, generate a csmith program, keep it only if Clang's -O0
           build is clean under AddressSanitizer and UndefinedBehaviorSanitizer on
           the host, then compile it with MCC at every level for every selected
           configuration and compare the exit code and the checksum output with
           Clang's -O0 build for the same target (the host, i386, or a Linux
           target under qemu-user, linked as tests/run_qemu.py links).
  check    The interestingness test of a reduction: exit 0 when FILE still fails
           as the specification (written by run --reduce) says.
  bisect   For a failing case, the optimization levels and the passes whose
           -fdisable-pass makes it pass.

The report (report.txt, report.json) depends only on the seeds, the options and
the tools (rows sorted, timings left out), but for programs near a time limit:
those may pass a limit on one run and miss it on another.
"""
import argparse
import concurrent.futures
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import host_arch  # noqa: E402
import run_qemu  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
LEVELS = run_qemu.LEVELS
# Programs about a tenth of csmith's default size, which MCC compiles at -O2 in a
# fraction of a second: more seeds per hour, and faster reductions.
DEFAULT_CSMITH_OPTIONS = "--max-funcs 4 --max-block-depth 3 --max-block-size 4 --max-expr-complexity 6"
SANITIZER_ENV = {"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1", "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"}
SANITIZER_REPORT = re.compile(rb"(ERROR: AddressSanitizer: [\w-]+|runtime error: [^\n]*|ERROR: LeakSanitizer|MemorySanitizer: [\w-]+)")
VALGRIND_ERROR = 99
# Clang warnings that mark a reduced program as relying on undefined or unspecified behavior.
REDUCTION_WARNINGS = ["-Werror=uninitialized", "-Werror=sometimes-uninitialized", "-Werror=return-type", "-Werror=implicit-int",
                      "-Werror=implicit-function-declaration", "-Werror=int-conversion", "-Werror=array-bounds",
                      "-Werror=incompatible-pointer-types", "-Werror=int-to-pointer-cast", "-Werror=pointer-to-int-cast",
                      "-Werror=main-return-type", "-Werror=unsequenced", "-Werror=format", "-Werror=incompatible-library-redeclaration",
                      "-Werror=pointer-integer-compare", "-Werror=incompatible-function-pointer-types"]


def _configs():
    """The configurations: MCC's architecture and flags, where the program runs (the host,
    when it runs the architecture natively, or qemu), qemu's CPU, the reference group
    sharing one Clang build, and the host CPU flags a host configuration needs."""
    configs = {
        "x86_64": dict(arch="x86_64", mcc_flags=[], runner="host", reference="x86_64", needs=[]),
        "x86_64-haswell": dict(arch="x86_64", mcc_flags=["-mcpu=haswell"], runner="host", reference="x86_64",
                               needs=["avx2", "bmi2", "fma"]),
        "x86_64-v4": dict(arch="x86_64", mcc_flags=["-mcpu=x86-64-v4"], runner="host", reference="x86_64",
                          needs=["avx512f", "avx512bw", "avx512dq", "avx512vl"]),
        "i486": dict(arch="x86", mcc_flags=["-mcpu=i486"], runner="host", reference="i386", needs=[]),
        "pentium4": dict(arch="x86", mcc_flags=["-mcpu=pentium4"], runner="host", reference="i386", needs=["sse2"]),
    }
    for name, target in sorted(run_qemu.TARGETS.items()):
        configs[name] = dict(arch=target["mcc"], mcc_flags=[], runner="qemu", qemu_arch=name, qemu_cpu="", reference=name, needs=[])
    for name in ("ppc64", "ppc64le"):
        for cpu in ("power9", "power10"):
            configs[name + "-" + cpu] = dict(arch=run_qemu.TARGETS[name]["mcc"], mcc_flags=["-mcpu=" + cpu], runner="qemu",
                                             qemu_arch=name, qemu_cpu=cpu, reference=name, needs=[])
    return configs


CONFIGS = _configs()


def execute(command, timeout, env=None, cwd=None, cpu_seconds=None):
    """(exit code, stdout, stderr); exit code None on a timeout, negative for a signal.
    cpu_seconds limits the processor time (SIGXCPU past it), which the load of
    other processes does not change as it changes the elapsed time; the shell
    sets it, as a function run in the child (preexec_fn) is unsafe in threads."""
    if cpu_seconds:
        command = ["sh", "-c", 'ulimit -S -t %d && exec "$@"' % cpu_seconds, "sh", *command]
    try:
        environment = dict(os.environ, **env) if env else None
        result = subprocess.run([str(part) for part in command], capture_output=True, timeout=timeout, env=environment, cwd=cwd)
        return result.returncode, result.stdout, result.stderr
    except subprocess.TimeoutExpired as error:
        return None, error.stdout or b"", error.stderr or b""
    except OSError as error:
        return 127, b"", str(error).encode("utf-8")


class Tools:
    """Paths and options shared by run, check and bisect."""

    def __init__(self, args):
        self.cc = args.cc
        self.mcc = Path(args.mcc).resolve()
        self.csmith = args.csmith
        self.csmith_include = Path(args.csmith_include).resolve()
        self.mcc_include = ROOT / "samples/mcc/includes"
        self.valgrind = args.valgrind
        self.mcc_timeout = args.mcc_timeout
        self.host_timeout = args.host_timeout
        self.qemu_timeout = args.qemu_timeout
        self.cpu_limit = args.cpu_limit
        self.sysroots = {}
        for arch in run_qemu.TARGETS:
            candidates = []
            if args.sysroots:
                base = Path(args.sysroots) / arch
                candidates = [base / "usr" / run_qemu.TARGETS[arch]["target"], base]
            found = next((path for path in candidates if (path / "lib/libc.so.6").exists()), None)
            if found:
                self.sysroots[arch] = found.resolve()
        for item in args.sysroot or []:
            arch, _, path = item.partition("=")
            self.sysroots[arch] = Path(path).resolve()
        self.qemu = {arch: shutil.which(target["qemu"]) for arch, target in run_qemu.TARGETS.items()}
        self.runs = {}
        self.links = {}
        self.probes = {}

    def host_flags(self, arch):
        """The C compiler's flags that build `arch` programs the host runs natively (tests/host_arch.sh), or None."""
        if arch not in self.runs:
            self.runs[arch] = host_arch.host_runs(arch)
        return self.runs[arch]

    def mcc_link_flags(self, config):
        """The C compiler's flags that link the configuration's MCC code on the host (tests/host_arch.sh)."""
        if config["runner"] != "host":
            return []
        key = " ".join(["-arch=" + config["arch"], *config["mcc_flags"]])
        if key not in self.links:
            self.links[key] = host_arch.mcc_link_flags(self.mcc, key)
        return self.links[key]

    def missing(self):
        """The tools a run needs that cannot be found."""
        needed = [self.cc, str(self.mcc), self.csmith] + (["valgrind"] if self.valgrind else [])
        return [tool for tool in needed if not shutil.which(tool)]

    def to_json(self):
        return dict(cc=self.cc, mcc=str(self.mcc), csmith=self.csmith, csmith_include=str(self.csmith_include), valgrind=self.valgrind,
                    mcc_timeout=self.mcc_timeout, host_timeout=self.host_timeout, qemu_timeout=self.qemu_timeout, cpu_limit=self.cpu_limit,
                    sysroots={arch: str(path) for arch, path in self.sysroots.items()},
                    qemu={arch: path for arch, path in self.qemu.items() if path})

    @classmethod
    def from_json(cls, data):
        tools = cls.__new__(cls)
        tools.cc = data["cc"]
        tools.mcc = Path(data["mcc"])
        tools.csmith = data["csmith"]
        tools.csmith_include = Path(data["csmith_include"])
        tools.mcc_include = ROOT / "samples/mcc/includes"
        tools.valgrind = data["valgrind"]
        tools.mcc_timeout = data["mcc_timeout"]
        tools.host_timeout = data["host_timeout"]
        tools.qemu_timeout = data["qemu_timeout"]
        tools.cpu_limit = data["cpu_limit"]
        tools.sysroots = {arch: Path(path) for arch, path in data["sysroots"].items()}
        tools.qemu = data["qemu"]
        tools.runs = {}
        tools.links = {}
        tools.probes = {}
        return tools

    def unavailable(self, config):
        """Why a configuration cannot run here, or None."""
        if not config["arch"]:
            return "MCC emits no code for this Linux target"
        if config["runner"] == "qemu":
            arch = config["qemu_arch"]
            if arch not in self.sysroots:
                return "no sysroot (--sysroots or --sysroot %s=DIR)" % arch
            if not self.qemu.get(arch):
                return "no " + run_qemu.TARGETS[arch]["qemu"]
        if config["runner"] == "host" and self.host_flags(config["arch"]) is None:
            return "the host does not run " + config["arch"]
        missing = [flag for flag in config["needs"] if flag not in host_cpu_flags()]
        if missing:
            return "the host CPU lacks " + " ".join(missing)
        flags = self.host_flags(config["arch"]) if config["runner"] == "host" else None
        if flags and not self.links_host(flags):
            return "%s cannot build and run a %s program here" % (self.cc, " ".join(flags))
        return None

    def links_host(self, flags):
        """Whether the host builds and runs programs with these C compiler flags (-m32: a multilib C library)."""
        key = tuple(flags)
        if key not in self.probes:
            with tempfile.TemporaryDirectory() as folder:
                source = Path(folder) / "probe.c"
                source.write_text("int main(void) { return 0; }\n", encoding="utf-8")
                binary = Path(folder) / "probe"
                code, _, _ = execute([self.cc, *flags, source, "-o", binary], self.mcc_timeout)
                self.probes[key] = code == 0 and execute([binary], self.host_timeout)[0] == 0
        return self.probes[key]

    def timeout(self, config):
        return self.qemu_timeout if config["runner"] == "qemu" else self.host_timeout

    def clang(self, config, sources, output, extra):
        """Clang compiling (or linking) for the configuration's target."""
        if config["runner"] == "qemu":
            arch = config["qemu_arch"]
            if "-c" in extra:
                return run_qemu.compiler_command(self.cc, arch, self.sysroots[arch]) + extra + sources + ["-o", output]
            return run_qemu.link_command(self.cc, arch, self.sysroots[arch], extra + sources, output)
        machine = self.host_flags(config["arch"]) or []
        tail = [] if "-c" in extra else ["-lm"]
        return [self.cc] + machine + extra + sources + ["-o", output] + tail

    def run_program(self, config, binary):
        if config["runner"] == "qemu":
            arch = config["qemu_arch"]
            prefix = run_qemu.qemu_command(self.qemu[arch], self.sysroots[arch], config["qemu_cpu"])
        else:
            prefix = []
        return execute(prefix + [binary], self.timeout(config))

    def mcc_command(self, config, level, source, assembly, extra=()):
        prefix = ["valgrind", "-q", "--error-exitcode=%d" % VALGRIND_ERROR, "--leak-check=no"] if self.valgrind else []
        flags = ["-I" + str(self.csmith_include), *config["mcc_flags"], *extra]
        return prefix + run_qemu.mcc_command(self.mcc, config["arch"], "c99", level, [source], assembly, flags)

    def check_timeout(self, config, kind):
        """The longest one interestingness check of a reduction may take: the sum of its stages' limits."""
        if kind.startswith("mcc-"):
            return 2 * self.mcc_timeout
        return 8 * self.mcc_timeout + 2 * self.host_timeout + 3 * self.timeout(config)


_HOST_FLAGS = None


def host_cpu_flags():
    global _HOST_FLAGS
    if _HOST_FLAGS is None:
        _HOST_FLAGS = set()
        try:
            for line in Path("/proc/cpuinfo").read_text().splitlines():
                if line.startswith("flags"):
                    _HOST_FLAGS = set(line.split(":", 1)[1].split())
                    break
        except OSError:
            pass
    return _HOST_FLAGS


def first_diagnostic(text):
    """The first error line of a compiler or assembler, without its file and position."""
    lines = text.decode("utf-8", "replace").splitlines()
    for index, line in enumerate(lines):
        if "error" in line or "Error" in line:
            message = re.sub(r"^.*?:\d+:(\d+:)?\s*", "", line).strip()[:200]
            # Clang quotes the rejected line with a caret under it: keep its mnemonic, not its registers.
            quoted = index + 2 < len(lines) and "^" in lines[index + 2] and lines[index + 1].split()
            return message + (" (" + quoted[0] + ")" if quoted else "")
    return lines[0].strip()[:200] if lines else ""


def mcc_outcome(tools, code, stderr):
    """Classify a failed MCC run: (kind, detail)."""
    if code is None:
        return "mcc-timeout", ""
    report = SANITIZER_REPORT.search(stderr)
    if report:
        return "mcc-crash", report.group(1).decode("utf-8", "replace")[:200]
    if tools.valgrind and code == VALGRIND_ERROR:
        match = re.search(rb"==\d+== ([A-Z][^\n]*)", stderr)
        return "mcc-valgrind", match.group(1).decode("utf-8", "replace")[:200] if match else ""
    if code < 0 or code >= 128:
        return "mcc-crash", "signal %d" % (-code if code < 0 else code - 128)
    return "mcc-reject", first_diagnostic(stderr)


def compile_and_run(tools, config, level, source, folder, stem, expected, extra=()):
    """Build source with MCC for one configuration and level and compare it with the
    reference (exit, stdout). Returns (kind, detail); kind "pass" when equal."""
    assembly = folder / (stem + ".s")
    obj = folder / (stem + ".o")
    binary = folder / stem
    code, _, stderr = execute(tools.mcc_command(config, level, source, assembly, extra), tools.mcc_timeout,
                              env=SANITIZER_ENV)
    (folder / (stem + ".mcc.log")).write_bytes(stderr)
    if code != 0:
        return mcc_outcome(tools, code, stderr)
    code, _, stderr = execute(tools.clang(config, [assembly], obj, ["-c"]), tools.mcc_timeout)
    if code != 0:
        (folder / (stem + ".as.log")).write_bytes(stderr)
        return "asm-fail", first_diagnostic(stderr)
    code, _, stderr = execute(tools.clang(config, [obj], binary, tools.mcc_link_flags(config)), tools.mcc_timeout)
    if code != 0:
        (folder / (stem + ".ld.log")).write_bytes(stderr)
        return "link-fail", first_diagnostic(stderr)
    code, stdout, stderr = tools.run_program(config, binary)
    if code is None:
        return "run-timeout", ""
    if (code, stdout) == expected:
        for path in (assembly, obj, binary, folder / (stem + ".mcc.log")):
            path.unlink(missing_ok=True)
        return "pass", ""
    (folder / (stem + ".out")).write_bytes(stdout + stderr)
    if code < 0:
        return "run-crash", "signal %d" % -code
    return "wrong-code", "exit %d, expected %d" % (code, expected[0]) if code != expected[0] else "output differs"


def reference_build(tools, config, source, folder, extra=()):
    """Clang -O0 for the configuration's target: (exit, stdout), or a string saying why not."""
    binary = folder / ("reference_" + config["reference"])
    code, _, stderr = execute(tools.clang(config, [source], binary, ["-std=c99", "-w", "-O0", "-I" + str(tools.csmith_include), *extra]),
                              tools.mcc_timeout)
    if code != 0:
        return "reference build failed: " + first_diagnostic(stderr)
    code, stdout, _ = tools.run_program(config, binary)
    binary.unlink(missing_ok=True)
    if code is None:
        return "reference timed out"
    if code < 0:
        return "reference crashed (signal %d)" % -code
    return code, stdout


def sanitizer_clean(tools, source, folder, warnings=(), sanitizers="address,undefined"):
    """True when Clang's host -O0 build of source is clean under the sanitizers."""
    binary = folder / "sanitized"
    command = [tools.cc, "-std=c99", "-O0", "-Wno-everything", *warnings, "-fsanitize=" + sanitizers, "-fno-sanitize-recover=all",
               "-I" + str(tools.csmith_include), source, "-o", binary, "-lm"]
    code, _, _ = execute(command, tools.mcc_timeout)
    if code != 0:
        return False, "sanitizer build failed"
    code, _, stderr = execute([binary], tools.host_timeout, env=SANITIZER_ENV, cpu_seconds=tools.cpu_limit)
    binary.unlink(missing_ok=True)
    if code is None:
        return False, "runs over %d seconds under the sanitizers" % tools.host_timeout
    if code in (-signal.SIGXCPU, -signal.SIGKILL):
        return False, "runs over %d CPU seconds under the sanitizers" % tools.cpu_limit
    if code != 0 or SANITIZER_REPORT.search(stderr):
        report = SANITIZER_REPORT.search(stderr)
        return False, report.group(1).decode("utf-8", "replace")[:120] if report else "exit %d" % code
    return True, ""


def fuzz_seed(tools, seed, configs, levels, csmith_options, out):
    folder = out / "work" / str(seed)
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    try:
        return fuzz_seed_in(tools, seed, configs, levels, csmith_options, out, folder)
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def fuzz_seed_in(tools, seed, configs, levels, csmith_options, out, folder):
    source = folder / ("seed%d.c" % seed)
    code, _, stderr = execute([tools.csmith, "--seed", str(seed), *csmith_options.split(), "-o", source], 300)
    record = dict(seed=seed, status="run", rows=[])
    if code != 0:
        record.update(status="skipped", reason="csmith failed: " + first_diagnostic(stderr))
    else:
        clean, reason = sanitizer_clean(tools, source, folder)
        if not clean:
            record.update(status="skipped", reason=reason)
    if record["status"] == "run":
        references = {}
        for name in configs:
            config = CONFIGS[name]
            group = config["reference"]
            if group not in references:
                references[group] = reference_build(tools, config, source, folder)
            expected = references[group]
            for level in levels:
                if isinstance(expected, str):
                    record["rows"].append(dict(config=name, level=level, kind="skipped", detail=expected))
                    continue
                kind, detail = compile_and_run(tools, config, level, source, folder, "%s_O%s" % (name, level), expected)
                record["rows"].append(dict(config=name, level=level, kind=kind, detail=detail))
    if any(row["kind"] not in ("pass", "skipped") for row in record["rows"]):
        keep = out / "failures" / str(seed)
        shutil.rmtree(keep, ignore_errors=True)
        shutil.move(str(folder), str(keep))
    return record


def write_report(out, records, configs, unavailable, levels, command):
    records = sorted(records, key=lambda record: record["seed"])
    run = [record for record in records if record["status"] == "run"]
    skipped = {}
    for record in records:
        if record["status"] == "skipped":
            skipped[record["reason"]] = skipped.get(record["reason"], 0) + 1
    lines = ["command: " + command, "seeds: %d generated, %d compared" % (len(records), len(run))]
    for reason in sorted(skipped):
        lines.append("  skipped, %s: %d" % (reason, skipped[reason]))
    for name in sorted(unavailable):
        lines.append("configuration %s not run: %s" % (name, unavailable[name]))
    lines.append("")
    lines.append("passing cases (passed/compared) per configuration and level:")
    lines.append("%-18s" % "config" + "".join("%12s" % ("O" + level) for level in levels))
    for name in configs:
        cells = []
        for level in levels:
            rows = [row for record in run for row in record["rows"] if row["config"] == name and row["level"] == level]
            compared = [row for row in rows if row["kind"] != "skipped"]
            passed = sum(row["kind"] == "pass" for row in compared)
            cells.append("%12s" % ("%d/%d" % (passed, len(compared))))
        lines.append("%-18s" % name + "".join(cells))
    signatures = {}
    lines.append("")
    lines.append("failures:")
    for record in run:
        for row in record["rows"]:
            if row["kind"] in ("pass", "skipped"):
                continue
            lines.append("  seed %d %s O%s %s: %s" % (record["seed"], row["config"], row["level"], row["kind"], row["detail"]))
            key = (row["kind"], row["detail"] if row["kind"] in ("mcc-reject", "mcc-crash", "asm-fail", "link-fail", "mcc-valgrind")
                   else row["config"])
            signatures.setdefault(key, []).append((record["seed"], row["config"], row["level"]))
    lines.append("")
    lines.append("distinct signatures (kind, message or configuration: seeds):")
    for key in sorted(signatures):
        seeds = sorted({seed for seed, _, _ in signatures[key]})
        lines.append("  %s, %s: %d cases, seeds %s" % (key[0], key[1], len(signatures[key]), " ".join(map(str, seeds[:12]))
                                                       + (" ..." if len(seeds) > 12 else "")))
    (out / "report.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    (out / "report.json").write_text(json.dumps(records, indent=1, sort_keys=True), encoding="utf-8")
    return signatures


def parse_seeds(text):
    seeds = []
    for part in text.split(","):
        first, _, last = part.partition("-")
        seeds.extend(range(int(first), int(last or first) + 1))
    return seeds


def reduction_spec(tools, kind, detail, config_name, level):
    return dict(tools=tools.to_json(), kind=kind, detail=detail, config=config_name, level=level)


def interesting(spec, source):
    """True when source fails as the specification says: same kind and, for a rejection,
    a crash or an assembler error, the same message."""
    tools = Tools.from_json(spec["tools"])
    config = CONFIGS[spec["config"]]
    folder = Path(source).resolve().parent
    source = Path(source).resolve()
    kind = spec["kind"]
    # The reduced program must stay valid C that Clang accepts without the warnings of undefined behavior.
    code, _, _ = execute([tools.cc, "-std=c99", "-fsyntax-only", "-Wno-everything", *REDUCTION_WARNINGS, "-I" + str(tools.csmith_include), source],
                         tools.mcc_timeout)
    if code != 0:
        return False
    if kind in ("mcc-reject", "mcc-crash", "mcc-timeout", "mcc-valgrind"):
        assembly = folder / "check.s"
        code, _, stderr = execute(tools.mcc_command(config, spec["level"], source, assembly), tools.mcc_timeout, env=SANITIZER_ENV)
        if code == 0:
            return False
        found = mcc_outcome(tools, code, stderr)
        return found[0] == kind and (kind == "mcc-timeout" or found[1] == spec["detail"])
    # csmith never reads memory it did not write; a reduction can come to, and
    # the warnings see only some of those reads: MemorySanitizer sees the rest.
    for sanitizers in ("address,undefined", "memory"):
        clean, _ = sanitizer_clean(tools, source, folder, REDUCTION_WARNINGS, sanitizers)
        if not clean:
            return False
    expected = reference_build(tools, config, source, folder)
    # Behavior the program does not define often changes with Clang's level: both must agree.
    if isinstance(expected, str) or reference_build(tools, config, source, folder, ["-O2"]) != expected:
        return False
    found = compile_and_run(tools, config, spec["level"], source, folder, "check", expected)
    if kind in ("asm-fail", "link-fail"):
        return found == (kind, spec["detail"])
    return found[0] == kind


def reduce_failure(tools, out, seed, row, jobs):
    """Run cvise on one failure; returns the reduced file, or None."""
    config = CONFIGS[row["config"]]
    folder = out / "reduce" / ("%d_%s_O%s" % (seed, row["config"], row["level"]))
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    original = out / "failures" / str(seed) / ("seed%d.c" % seed)
    spec = reduction_spec(tools, row["kind"], row["detail"], row["config"], row["level"])
    spec_path = folder / "spec.json"
    spec_path.write_text(json.dumps(spec, indent=1, sort_keys=True), encoding="utf-8")
    case = folder / "case.c"
    # Reduce MCC's preprocessed program when it still fails: it needs no headers.
    preprocessed = folder / "preprocessed.c"
    execute([tools.mcc, "-E", "-arch=" + config["arch"], "-std=c99", "-I" + str(tools.mcc_include), "-I" + str(tools.csmith_include),
             original, "-o", preprocessed], tools.mcc_timeout)
    if preprocessed.exists() and interesting(spec, preprocessed):
        shutil.copy(preprocessed, case)
    elif interesting(spec, original):
        shutil.copy(original, case)
    else:
        return None
    script = folder / "interesting.sh"
    script.write_text("#!/bin/sh\nexec %s -I %s check %s case.c\n" % tuple(shlex.quote(str(part)) for part in (sys.executable, Path(__file__).resolve(),
                                                                                                          spec_path)), encoding="utf-8")
    script.chmod(0o755)
    with open(folder / "cvise.log", "wb") as log:
        code = subprocess.run(["cvise", "--n", str(jobs), "--tidy", "--timeout", str(tools.check_timeout(config, row["kind"])), str(script), case.name],
                              stdout=log, stderr=subprocess.STDOUT, cwd=folder).returncode
    for leftover in list(folder.glob("check*")) + [folder / "sanitized"] + list(folder.glob("reference_*")):
        leftover.unlink(missing_ok=True)
    return case if code == 0 else None


def command_run(args):
    tools = Tools(args)
    missing = tools.missing() + (["cvise"] if args.reduce and not shutil.which("cvise") else [])
    if missing:
        raise SystemExit("not found: " + " ".join(missing))
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    configs = args.configs.split(",") if args.configs else list(CONFIGS)
    for name in configs:
        if name not in CONFIGS:
            raise SystemExit("unknown configuration %s; known: %s" % (name, " ".join(CONFIGS)))
    levels = args.levels.split(",")
    available = []
    unavailable = {}
    for name in configs:
        reason = tools.unavailable(CONFIGS[name])
        if reason:
            print("skipping %s: %s" % (name, reason), flush=True)
            unavailable[name] = reason
        else:
            available.append(name)
    seeds = parse_seeds(args.seeds)
    records = []
    command = " ".join(["fuzz_csmith.py"] + sys.argv[1:])
    (out / "tools.json").write_text(json.dumps(tools.to_json(), indent=1, sort_keys=True), encoding="utf-8")
    # The report is rewritten after every seed, so a campaign stopped early keeps its results.
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = {pool.submit(fuzz_seed, tools, seed, available, levels, args.csmith_options, out): seed for seed in seeds}
        for future in concurrent.futures.as_completed(futures):
            record = future.result()
            records.append(record)
            failures = [row for row in record["rows"] if row["kind"] not in ("pass", "skipped")]
            state = record.get("reason") if record["status"] == "skipped" else ("%d failures" % len(failures) if failures else "pass")
            print("seed %d: %s" % (record["seed"], state), flush=True)
            signatures = write_report(out, records, available, unavailable, levels, command)
    signatures = write_report(out, records, available, unavailable, levels, command)
    shutil.rmtree(out / "work", ignore_errors=True)
    print((out / "report.txt").read_text(), end="")
    if args.reduce:
        by_seed = {record["seed"]: record for record in records}
        for key in sorted(signatures)[:args.reduce]:
            seed, name, level = signatures[key][0]
            row = next(row for row in by_seed[seed]["rows"] if row["config"] == name and row["level"] == level)
            reduced = reduce_failure(tools, out, seed, row, args.reduce_jobs)
            print("reduced %s, %s: %s" % (key[0], key[1], reduced or "not reproducible"), flush=True)
    return 1 if signatures else 0


def command_reduce(args):
    """Reduce one failure of an earlier run (its report.json and tools.json in --out)."""
    out = Path(args.out).resolve()
    tools = Tools.from_json(json.loads((out / "tools.json").read_text(encoding="utf-8")))
    records = json.loads((out / "report.json").read_text(encoding="utf-8"))
    record = next((record for record in records if record["seed"] == args.seed), None)
    row = next((row for row in record["rows"] if row["config"] == args.config and row["level"] == args.level), None) if record else None
    if not row or row["kind"] in ("pass", "skipped"):
        raise SystemExit("seed %d has no failure for %s at O%s" % (args.seed, args.config, args.level))
    reduced = reduce_failure(tools, out, args.seed, row, args.reduce_jobs)
    print(reduced or "not reproducible")
    return 0 if reduced else 1


def command_check(args):
    spec = json.loads(Path(args.spec).read_text(encoding="utf-8"))
    return 0 if interesting(spec, args.file) else 1


def command_bisect(args):
    """Report which levels fail and which single disabled pass makes the failing level pass."""
    spec = json.loads(Path(args.spec).read_text(encoding="utf-8"))
    tools = Tools.from_json(spec["tools"])
    config = CONFIGS[spec["config"]]
    source = Path(args.file).resolve()
    folder = Path(args.out).resolve()
    folder.mkdir(parents=True, exist_ok=True)
    expected = reference_build(tools, config, source, folder)
    if isinstance(expected, str):
        print(expected)
        return 1
    failing = []
    for level in LEVELS:
        kind, detail = compile_and_run(tools, config, level, source, folder, "bisect_O" + level, expected)
        print("O%s: %s %s" % (level, kind, detail), flush=True)
        if kind != "pass":
            failing.append(level)
    if not failing:
        return 0
    # MCC lists its passes when it is given an unknown one.
    _, _, stderr = execute([tools.mcc, "-fdisable-pass=", "-"], 30)
    passes = stderr.decode("utf-8", "replace").split("the passes are:")[-1].split()
    level = failing[-1]
    for name in passes:
        kind, _ = compile_and_run(tools, config, level, source, folder, "bisect_no_" + name, expected, ["-fdisable-pass=" + name])
        if kind == "pass":
            print("O%s passes with -fdisable-pass=%s" % (level, name), flush=True)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("run", help="fuzz a range of seeds")
    run.add_argument("--seeds", default="1-100", help="seeds, e.g. 1-500 or 3,7,10-20")
    run.add_argument("--configs", default="", help="comma-separated configurations (default: every one this host can run): " + " ".join(CONFIGS))
    run.add_argument("--levels", default=",".join(LEVELS), help="MCC levels, e.g. 0,2")
    run.add_argument("-j", "--jobs", type=int, default=4, help="seeds run in parallel")
    run.add_argument("--out", default=str(ROOT / "build/fuzz-csmith"), help="report, failures and reductions")
    run.add_argument("--cc", default="clang")
    run.add_argument("--mcc", default=str(ROOT / "samples/mcc/mcc"), help="the MCC under test (e.g. a sanitizer build)")
    run.add_argument("--csmith", default="csmith")
    run.add_argument("--csmith-include", default="/usr/include", help="the directory holding csmith.h")
    run.add_argument("--csmith-options", default=DEFAULT_CSMITH_OPTIONS)
    run.add_argument("--sysroots", default="", help="DIR: DIR/<arch>[/usr/<triple>] is each qemu target's sysroot")
    run.add_argument("--sysroot", action="append", help="ARCH=DIR for one target")
    run.add_argument("--valgrind", action="store_true", help="run MCC itself under valgrind's memcheck")
    run.add_argument("--mcc-timeout", type=int, default=300, help="seconds for one MCC, Clang or linker run")
    run.add_argument("--host-timeout", type=int, default=10, help="seconds for one program run on the host")
    run.add_argument("--qemu-timeout", type=int, default=60, help="seconds for one program run under qemu")
    run.add_argument("--cpu-limit", type=int, default=2, help="CPU seconds a program may take under the sanitizers (slower seeds are skipped)")
    run.add_argument("--reduce", type=int, default=0, help="reduce the first N distinct failures with cvise")
    run.add_argument("--reduce-jobs", type=int, default=2, help="cvise's parallel tests")
    run.set_defaults(handler=command_run)
    reduce = commands.add_parser("reduce", help="reduce one failure of an earlier run with cvise")
    reduce.add_argument("seed", type=int)
    reduce.add_argument("config")
    reduce.add_argument("level")
    reduce.add_argument("--out", default=str(ROOT / "build/fuzz-csmith"))
    reduce.add_argument("--reduce-jobs", type=int, default=2)
    reduce.set_defaults(handler=command_reduce)
    check = commands.add_parser("check", help="interestingness test of a reduction")
    check.add_argument("spec")
    check.add_argument("file")
    check.set_defaults(handler=command_check)
    bisect = commands.add_parser("bisect", help="levels and passes of a failing case")
    bisect.add_argument("spec")
    bisect.add_argument("file")
    bisect.add_argument("--out", default=str(ROOT / "build/fuzz-csmith/bisect"))
    bisect.set_defaults(handler=command_bisect)
    args = parser.parse_args()
    return args.handler(args)


if __name__ == "__main__":
    raise SystemExit(main())
