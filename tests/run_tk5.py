#!/usr/bin/env python3
"""Assemble and run ANVIL's S/370 output under MVS 3.8 (TK5 on Hercules).

The jobs go to the card reader socket (port 3505) and the printer file
(prt/prt00e.txt) returns their output.  Assembler XF (IFOX00) assembles,
the linkage editor (IEWL) links with PDPCLIB (the C library of GCCMVS, part
of TK5), and a program runs as a job step: its return code is the step's
condition code.  Only S/370 runs here: MVS 3.8 has neither 31-bit nor
64-bit addressing.

  run_tk5.py --tk5 DIR [--start] asm FILE.s...
      Assembles each file; reports each step's return code (0 expected).
  run_tk5.py --tk5 DIR [--start] run [--driver MAIN.c] [--expect-rc N]
                                     [--expect FILE] FILE.s...
      Assembles the files (and compiles the C driver with GCCMVS), links
      them with PDPCLIB, runs the program and checks its return code and,
      with --expect, that each line of FILE is a whole line of the program's
      output, in order.
  run_tk5.py --tk5 DIR [--start] exec [--mcc MCC] [--mcc-flags FLAGS]
                                      [--clang CLANG] [--clang-flags FLAGS]
                                      [--ppc32-sysroot DIR] FILE.c...
      Compiles each C program with MCC (--target=s370-mvs) and with clang,
      runs it on MVS (linked with PDPCLIB) and clang's build as reference,
      and compares their output lines (standard output, then standard
      error) and return codes (their low 8 bits): PASS, FAIL (with
      the reason: MCC's compilation, the link's unresolved names, an abend,
      the first differing line) or SKIP (clang does not build or run it).
      The reference runs on the host, built for an ILP32 target it runs
      (32-bit PowerPC or x86, tests/host_arch.sh) with unsigned char, or,
      with --ppc32-sysroot (tests/run_qemu.py's
      --sysroot for ppc32), as 32-bit PowerPC Linux under qemu-user:
      ILP32, unsigned char and big-endian, as S/370 is.

With --start the harness starts Hercules on DIR, refusing when a Hercules
process already runs, and shuts MVS and that Hercules down at the end;
otherwise TK5 must be running.  Use a copy of the TK5 directory, and one
harness at a time on it: the jobs write its spool and printer files.
"""

import argparse
import os
import re
import signal
import socket
import subprocess
import sys
import tempfile
import time

import host_arch
import run_qemu

JOB_CARD = ("//{name:<8} JOB (1),'ANVIL',CLASS=A,MSGCLASS=A,MSGLEVEL=(1,1),\n"
            "//             USER={user},PASSWORD={password},REGION=8M\n")
SCRATCH = "UNIT=SYSALLDA,SPACE=(CYL,(5,5))"
# PDPCLIB's start-up routine: it obtains the stack (the save areas the OS
# linkage chains at offset 76) and calls MAIN.  The linkage editor's library
# search resolves only a referenced name, so a stub (as GCCMVS's own main
# module holds) references it.
CRT0 = "@@CRT0"
CRT0_STUB = ["@@ANVSTB CSECT", "         USING *,15", "         L     15,=V(%s)" % CRT0, "         BR    15",
             "         LTORG", "         END"]
# The program's output is what the job prints between the linkage editor's
# listing, which ends with this line, and the mark a last step prints.
LINK_END = "AUTHORIZATION CODE IS"
END_MARK = "ANVIL END OF PROGRAM OUTPUT"
REPOSITORY = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def card_lines(path):
    """The statements of an assembler source or C file, as 80-column cards."""
    lines = []
    with open(path, encoding="latin-1") as source:
        for number, line in enumerate(source, 1):
            line = line.rstrip("\n")
            if len(line) > 80:
                raise SystemExit("%s:%d: a line longer than 80 columns" % (path, number))
            if line.startswith("/*") or line.startswith("//"):
                raise SystemExit("%s:%d: a line starting with /* or // ends an inline data set" % (path, number))
            lines.append(line)
    return lines


def assemble_step(step, path, punch, lines=None):
    """An IFOX00 step of `path` (or of `lines`): listing to the printer,
    object deck to `punch` (or none)."""
    text = "//%-8s EXEC PGM=IFOX00,PARM='%s'\n" % (step, "DECK,NOLOAD,NOXREF" if punch else "NODECK,NOLOAD,NOXREF")
    text += "//SYSLIB   DD DSN=SYS1.MACLIB,DISP=SHR\n"
    for unit in ("SYSUT1", "SYSUT2", "SYSUT3"):
        text += "//%-8s DD %s\n" % (unit, SCRATCH)
    text += "//SYSPRINT DD SYSOUT=*\n"
    if punch:
        text += "//SYSPUNCH DD DSN=&&%s,DISP=(MOD,PASS),UNIT=SYSALLDA,\n//            SPACE=(80,(500,500))\n" % punch
    text += "//SYSIN    DD *\n" + "\n".join(lines if lines is not None else card_lines(path)) + "\n/*\n"
    return text


def gcc_steps(driver):
    """GCCMVS compiles the C driver to assembler; IFOX00 assembles it."""
    text = "//COMP     EXEC PGM=GCC,PARM='-S -O1 -o dd:out -'\n"
    text += "//INCLUDE  DD DSN=PDPCLIB.INCLUDE,DISP=SHR,DCB=BLKSIZE=32720\n"
    text += "//SYSINCL  DD DSN=PDPCLIB.INCLUDE,DISP=SHR,DCB=BLKSIZE=32720\n"
    text += "//OUT      DD DSN=&&GCCASM,DISP=(,PASS),UNIT=SYSALLDA,\n"
    text += "//            DCB=(LRECL=80,BLKSIZE=6160,RECFM=FB),\n"
    text += "//            SPACE=(6160,(500,500))\n"
    text += "//SYSPRINT DD SYSOUT=*\n//SYSTERM  DD SYSOUT=*\n"
    text += "//SYSIN    DD *\n" + "\n".join(card_lines(driver)) + "\n/*\n"
    text += "//DRVASM   EXEC PGM=IFOX00,PARM='DECK,NOLIST',COND=(4,LT,COMP)\n"
    text += "//SYSLIB   DD DSN=SYS1.MACLIB,DISP=SHR,DCB=BLKSIZE=32720\n"
    text += "//         DD DSN=PDPCLIB.MACLIB,DISP=SHR\n"
    for unit in ("SYSUT1", "SYSUT2", "SYSUT3"):
        text += "//%-8s DD %s\n" % (unit, SCRATCH)
    text += "//SYSPRINT DD SYSOUT=*\n"
    text += "//SYSPUNCH DD DSN=&&OBJ,DISP=(MOD,PASS),UNIT=SYSALLDA,\n//            SPACE=(80,(500,500))\n"
    text += "//SYSIN    DD DSN=&&GCCASM,DISP=(OLD,DELETE)\n"
    return text


def link_and_go(time_limit=None):
    """Links the objects with PDPCLIB and runs the program (at most
    `time_limit` minutes of CPU), then prints END_MARK, even after an
    abend."""
    text = "//LKED     EXEC PGM=IEWL,PARM='LIST,MAP',COND=(4,LT)\n"
    text += "//SYSLIN   DD DSN=&&OBJ,DISP=(OLD,DELETE)\n"
    text += "//         DD *\n         ENTRY %s\n/*\n" % CRT0
    text += "//SYSLIB   DD DSN=PDPCLIB.NCALIB,DISP=SHR\n"
    text += "//SYSUT1   DD UNIT=SYSALLDA,SPACE=(CYL,(2,1))\n"
    text += "//SYSPRINT DD SYSOUT=*\n"
    text += "//SYSLMOD  DD DSN=&&GOSET(GO),UNIT=SYSALLDA,\n//            SPACE=(1024,(50,20,1)),DISP=(MOD,PASS)\n"
    text += "//GO       EXEC PGM=*.LKED.SYSLMOD,COND=(4,LT)%s\n" % (",TIME=%d" % time_limit if time_limit else "")
    text += "//SYSPRINT DD SYSOUT=*\n//SYSTERM  DD SYSOUT=*\n//SYSIN    DD DUMMY\n"
    text += "//ENDMARK  EXEC PGM=IEBGENER,COND=EVEN\n//SYSPRINT DD DUMMY\n//SYSIN    DD DUMMY\n"
    text += "//SYSUT2   DD SYSOUT=*\n//SYSUT1   DD *\n%s\n/*\n" % END_MARK
    return text


def program_lines(text):
    """The program's printed lines (standard output, then standard error),
    each without the carriage control's page eject (CR, FF) and trailing
    blanks; None when the job printed no linkage editor listing or no end
    mark."""
    start = text.rfind(LINK_END)
    end = text.find(END_MARK, start)
    if start < 0 or end < 0:
        return None
    lines = text[text.index("\n", start) + 1:end].split("\n")
    # The last piece is the start of the mark's own line.
    return [line.lstrip("\r\f").rstrip() for line in lines[:-1]]


def unresolved_names(text):
    """The names the linkage editor could not resolve (IEW0132)."""
    return sorted(set(re.findall(r"^IEW0132\s+(\S+)", text, re.MULTILINE)))


class Tk5:
    def __init__(self, args):
        self.dir = os.path.abspath(args.tk5)
        self.host = args.host
        self.port = args.port
        self.user = args.user
        self.password = args.password
        self.printer = os.path.join(self.dir, "prt", "prt00e.txt")
        self.process = None
        self.log = None
        self.up = False
        self.jobs = 0
        self.prefix = "AV%02d" % (os.getpid() % 100)

    def job_name(self):
        self.jobs += 1
        return "%s%04d" % (self.prefix, self.jobs)

    @staticmethod
    def running_hercules():
        found = []
        for entry in os.listdir("/proc"):
            if not entry.isdigit():
                continue
            try:
                with open("/proc/%s/cmdline" % entry, "rb") as cmdline:
                    argv = cmdline.read().split(b"\0")
            except OSError:
                continue
            if argv and os.path.basename(argv[0]) == b"hercules":
                found.append(int(entry))
        return found

    def start(self):
        others = self.running_hercules()
        if others:
            raise SystemExit("a Hercules process already runs (pid %s): stop it or omit --start" % ", ".join(map(str, others)))
        machine = {"x86_64": "64", "aarch64": "aarch64"}.get(os.uname().machine, "32")
        base = os.path.join(self.dir, "hercules", "linux", machine)
        env = dict(os.environ)
        env["PATH"] = os.path.join(base, "bin") + os.pathsep + env.get("PATH", "")
        libraries = [os.path.join(base, "lib"), os.path.join(base, "lib", "hercules")]
        env["LD_LIBRARY_PATH"] = os.pathsep.join(libraries + [part for part in env.get("LD_LIBRARY_PATH", "").split(os.pathsep) if part])
        env["HERCULES_RC"] = "scripts/ipl.rc"
        env.setdefault("REP101A", "specific")
        env.setdefault("CMD101A", "02")
        self.log = tempfile.NamedTemporaryFile(prefix="tk5-hercules-", suffix=".log", delete=False)
        try:
            self.process = subprocess.Popen(["hercules", "-d", "-f", "conf/tk5.cnf"], cwd=self.dir, env=env, stdin=subprocess.PIPE,
                                            stdout=self.log, stderr=subprocess.STDOUT, start_new_session=True)
        except OSError as error:
            self.log.close()
            os.unlink(self.log.name)
            raise SystemExit("Hercules did not start: %s" % error)
        self.up = self.wait_log(r"\$HASP309\s+INIT\s+1\s+INACTIVE", 600)
        if not self.up:
            log = self.log.name
            self.stop(keep_log=True)
            raise SystemExit("MVS did not come up (Hercules log: %s)" % log)

    def wait_log(self, pattern, seconds):
        expression = re.compile(pattern)
        for _ in range(seconds):
            if self.process.poll() is not None:
                return False
            with open(self.log.name, encoding="latin-1") as log:
                if expression.search(log.read()):
                    return True
            time.sleep(1)
        return False

    def console(self, command):
        self.process.stdin.write((command + "\n").encode())
        self.process.stdin.flush()

    def stop(self, keep_log=False):
        """Shuts MVS down when it came up (TK5's shutdown script ends
        Hercules), then ends the Hercules this harness started if it is
        still there: SIGTERM to its process group, then SIGKILL.  Hercules
        reads its console until end of file even after it terminates
        (HHC01412I), so the console is closed then."""
        if not self.process:
            return
        try:
            if self.process.poll() is None and self.up:
                try:
                    self.console("script scripts/shutdown")
                    self.wait_log(r"HHC01412I", 600)
                    self.process.stdin.close()
                    self.process.wait(timeout=60)
                except (OSError, subprocess.TimeoutExpired):
                    self.end_group()
            if self.process.poll() is None:
                self.end_group()
        finally:
            # An interruption of the shutdown (a signal, Ctrl-C) still ends
            # the Hercules this harness started.
            if self.process.poll() is None:
                self.end_group()
            self.log.close()
            if not keep_log:
                os.unlink(self.log.name)
            self.process = None

    def end_group(self):
        for sent in (signal.SIGTERM, signal.SIGKILL):
            try:
                os.killpg(self.process.pid, sent)
                self.process.wait(timeout=60)
                return
            except ProcessLookupError:
                return
            except subprocess.TimeoutExpired:
                continue

    def submit(self, name, jcl):
        """Sends the job and returns its printed output."""
        for number, line in enumerate(jcl.splitlines(), 1):
            if line.startswith("//") and len(line) > 71:
                raise SystemExit("job %s, line %d: a JCL statement past column 71" % (name, number))
        start = os.path.getsize(self.printer) if os.path.exists(self.printer) else 0
        try:
            with socket.create_connection((self.host, self.port)) as reader:
                reader.sendall(jcl.encode("latin-1"))
        except OSError as error:
            raise SystemExit("TK5's card reader is not reachable on %s:%d: %s" % (self.host, self.port, error))
        end = re.compile(r"\*\*\*\*A\s+END\s+JOB\s+\d+\s+%s\s" % re.escape(name))
        for _ in range(1800):
            time.sleep(1)
            if os.path.exists(self.printer) and os.path.getsize(self.printer) > start:
                with open(self.printer, "rb") as printer:
                    printer.seek(start)
                    text = printer.read().decode("latin-1")
                if end.search(text):
                    return text
        raise SystemExit("job %s printed no end within 30 minutes" % name)

    def step_codes(self, name, text):
        codes = {}
        for match in re.finditer(r"IEF142I %s (\S+)\s+- STEP WAS EXECUTED - COND CODE (\d+)" % re.escape(name), text):
            codes[match.group(1)] = int(match.group(2))
        return codes


def errors_of(text):
    """Assembler XF's flagged statements: the IFOnnn lines of the listing."""
    return [line.strip() for line in text.splitlines() if re.match(r"^\s+\d+\s+IFO\d+", line)]


def command_asm(tk5, args):
    failed = 0
    for begin in range(0, len(args.files), args.batch):
        chunk = args.files[begin:begin + args.batch]
        name = tk5.job_name()
        jcl = JOB_CARD.format(name=name, user=tk5.user, password=tk5.password)
        for index, path in enumerate(chunk):
            jcl += assemble_step("A%d" % index, path, None)
        text = tk5.submit(name, jcl)
        codes = tk5.step_codes(name, text)
        batch_failed = False
        for index, path in enumerate(chunk):
            code = codes.get("A%d" % index)
            if code != 0:
                failed += 1
                batch_failed = True
                print("RC %s %s" % ("none" if code is None else code, path))
        if batch_failed and args.listing:
            with open(args.listing, "a", encoding="latin-1") as listing:
                listing.write(text)
            for line in errors_of(text)[:20]:
                print("  " + line)
    print("assembled %d file(s), %d not at RC 0" % (len(args.files), failed))
    return 1 if failed else 0


def command_run(tk5, args):
    name = tk5.job_name()
    jcl = JOB_CARD.format(name=name, user=tk5.user, password=tk5.password)
    if args.driver:
        jcl += gcc_steps(args.driver)
    for index, path in enumerate(args.files):
        jcl += assemble_step("A%d" % index, path, "OBJ")
    jcl += assemble_step("STUB", None, "OBJ", CRT0_STUB)
    jcl += link_and_go()
    text = tk5.submit(name, jcl)
    if args.listing:
        with open(args.listing, "w", encoding="latin-1") as listing:
            listing.write(text)
    codes = tk5.step_codes(name, text)
    steps = (["COMP", "DRVASM"] if args.driver else []) + ["A%d" % i for i in range(len(args.files))] + ["STUB", "LKED"]
    for step in steps:
        if codes.get(step) is None or codes[step] > 4:
            print("step %s: RC %s" % (step, codes.get(step)))
            for line in errors_of(text)[:20]:
                print("  " + line)
            return 1
    code = codes.get("GO")
    failed = code != args.expect_rc
    print("program RC %s (expected %d)" % (code, args.expect_rc))
    if args.expect:
        printed = program_lines(text)
        if printed is None:
            print("the job printed no linkage editor listing or no end mark")
            return 1
        position = 0
        with open(args.expect, encoding="latin-1") as expected:
            for line in expected.read().splitlines():
                try:
                    position = printed.index(line, position) + 1
                except ValueError:
                    print("missing output line: %s" % line)
                    failed = True
                    break
    return 1 if failed else 0


def exec_one(tk5, args, path, work):
    """Runs one C program on the host and on MVS: (verdict, reason)."""
    name = os.path.splitext(os.path.basename(path))[0]
    std = run_qemu.exec_standard(name)
    reference = os.path.join(work, name)
    if args.ppc32_sysroot:
        command = run_qemu.link_command(args.clang, "ppc32", args.ppc32_sysroot, [path], reference, cflags=" ".join(["-std=" + std, "-w"] + args.clang_flags.split()))
        prefix = run_qemu.qemu_command(run_qemu.TARGETS["ppc32"]["qemu"], args.ppc32_sysroot)
    else:
        command = [args.clang] + args.host_flags + ["-funsigned-char"] + args.clang_flags.split() + ["-std=" + std, "-w", "-o", reference, path, "-lm"]
        prefix = []
    build = subprocess.run(command, capture_output=True)
    if build.returncode != 0:
        return "SKIP", "clang does not build it"
    try:
        # In the scratch directory: a crash's core file stays out of the tree.
        host = subprocess.run(prefix + [reference], stdin=subprocess.DEVNULL, capture_output=True, timeout=60, cwd=work)
    except subprocess.TimeoutExpired:
        return "SKIP", "the reference runs over 60 s"
    if host.returncode < 0:
        return "SKIP", "the reference ends by signal %d" % -host.returncode
    source = os.path.join(work, name + ".s")
    includes = os.path.join(REPOSITORY, "samples", "mcc", "includes")
    compiled = subprocess.run([args.mcc, "--target=s370-mvs", "-std=" + std] + args.mcc_flags.split() + ["-I", includes, "-o", source, path],
                              capture_output=True, text=True)
    if compiled.returncode != 0:
        return "FAIL", "MCC: " + (compiled.stderr.strip().splitlines() or ["no output"])[0]
    job = tk5.job_name()
    jcl = JOB_CARD.format(name=job, user=tk5.user, password=tk5.password)
    try:
        jcl += assemble_step("A0", source, "OBJ") + assemble_step("STUB", None, "OBJ", CRT0_STUB) + link_and_go(time_limit=1)
    except SystemExit as refusal:
        # A line no card holds fails this program, not the run.
        return "FAIL", str(refusal)
    text = tk5.submit(job, jcl)
    codes = tk5.step_codes(job, text)
    if codes.get("A0") != 0:
        return "FAIL", "Assembler XF: RC %s %s" % (codes.get("A0"), "; ".join(errors_of(text)[:3]))
    if codes.get("LKED") is None or codes["LKED"] > 4:
        return "FAIL", "link: unresolved %s" % (" ".join(unresolved_names(text)) or "(none named), RC %s" % codes.get("LKED"))
    if codes.get("GO") is None:
        return "FAIL", "the program ended abnormally"
    printed = program_lines(text)
    # MVS prints SYSPRINT, then SYSTERM: standard output, then standard error.
    expected = [line.rstrip() for line in (host.stdout + host.stderr).decode("latin-1").split("\n")]
    if expected and expected[-1] == "":
        expected.pop()
    if printed is None:
        return "FAIL", "the job printed no end mark"
    for number, (want, got) in enumerate(zip(expected, printed), 1):
        if want != got:
            return "FAIL", "line %d: %r, clang %r" % (number, got, want)
    if len(printed) != len(expected):
        return "FAIL", "%d lines, clang %d" % (len(printed), len(expected))
    # MVS keeps R15's low 12 bits as the condition code, Linux the low 8 as the exit status.
    if codes["GO"] & 0xFF != host.returncode:
        return "FAIL", "RC %d, clang %d" % (codes["GO"], host.returncode)
    return "PASS", ""


# The ILP32 targets a host reference may take, S/370's byte order first.
HOST_REFERENCES = ("ppc32", "x86")


def command_exec(tk5, args):
    if not args.ppc32_sysroot:
        hosted = [(arch, host_arch.host_runs(arch)) for arch in HOST_REFERENCES]
        hosted = [(arch, flags) for arch, flags in hosted if flags is not None]
        if not hosted:
            print("exec: the host runs none of %s natively; give --ppc32-sysroot" % ", ".join(HOST_REFERENCES))
            return 1
        args.host_flags = hosted[0][1]
    verdicts = {"PASS": 0, "FAIL": 0, "SKIP": 0}
    with tempfile.TemporaryDirectory(prefix="tk5-exec-") as work:
        for path in args.files:
            verdict, reason = exec_one(tk5, args, path, work)
            verdicts[verdict] += 1
            print("%s %s%s" % (verdict, path, ": " + reason if reason else ""), flush=True)
    print("%d passed, %d failed, %d skipped" % (verdicts["PASS"], verdicts["FAIL"], verdicts["SKIP"]))
    return 1 if verdicts["FAIL"] else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tk5", required=True, help="the TK5 directory (a copy: jobs write its spool and printer)")
    parser.add_argument("--start", action="store_true", help="start Hercules on --tk5 and shut it down at the end")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=3505, help="the card reader's socket")
    parser.add_argument("--user", default="HERC01")
    parser.add_argument("--password", default="CUL8TR")
    parser.add_argument("--listing", help="write the job output (asm: of the failing batches) to this file")
    commands = parser.add_subparsers(dest="command", required=True)
    asm = commands.add_parser("asm", help="assemble each file with IFOX00")
    asm.add_argument("--batch", type=int, default=60, help="assembly steps per job")
    asm.add_argument("files", nargs="+")
    run = commands.add_parser("run", help="assemble, link with PDPCLIB and run")
    run.add_argument("--driver", help="a C main compiled by GCCMVS")
    run.add_argument("--expect-rc", type=int, default=0)
    run.add_argument("--expect", help="lines the job output holds, in order")
    run.add_argument("files", nargs="+")
    execute = commands.add_parser("exec", help="compare C programs run under MVS with clang's build run on the host")
    execute.add_argument("--mcc", default=os.path.join(REPOSITORY, "samples", "mcc", "mcc"))
    execute.add_argument("--mcc-flags", default="-O2")
    execute.add_argument("--clang", default="clang")
    execute.add_argument("--clang-flags", default="", help="more flags for clang's reference build")
    execute.add_argument("--ppc32-sysroot", help="run the reference as 32-bit PowerPC Linux with this sysroot under qemu-user")
    execute.add_argument("files", nargs="+")
    args = parser.parse_args()
    if args.command == "asm" and args.batch < 1:
        parser.error("--batch takes at least 1")
    tk5 = Tk5(args)
    # A termination request ends the run through the cleanup below, which
    # stops the Hercules this harness started.
    for terminating in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(terminating, lambda number, frame: sys.exit(128 + number))
    try:
        if args.start:
            tk5.start()
        return {"asm": command_asm, "run": command_run, "exec": command_exec}[args.command](tk5, args)
    finally:
        tk5.stop()


if __name__ == "__main__":
    sys.exit(main())
