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
      with --expect, that each line of FILE appears in order in the job's
      output.

With --start the harness starts Hercules on DIR, refusing when a Hercules
process already runs, and shuts MVS and that Hercules down at the end;
otherwise TK5 must be running.  Use a copy of the TK5 directory: the jobs
write its spool and printer files.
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


def link_and_go():
    text = "//LKED     EXEC PGM=IEWL,PARM='LIST,MAP',COND=(4,LT)\n"
    text += "//SYSLIN   DD DSN=&&OBJ,DISP=(OLD,DELETE)\n"
    text += "//         DD *\n         ENTRY %s\n/*\n" % CRT0
    text += "//SYSLIB   DD DSN=PDPCLIB.NCALIB,DISP=SHR\n"
    text += "//SYSUT1   DD UNIT=SYSALLDA,SPACE=(CYL,(2,1))\n"
    text += "//SYSPRINT DD SYSOUT=*\n"
    text += "//SYSLMOD  DD DSN=&&GOSET(GO),UNIT=SYSALLDA,\n//            SPACE=(1024,(50,20,1)),DISP=(MOD,PASS)\n"
    text += "//GO       EXEC PGM=*.LKED.SYSLMOD,COND=(4,LT)\n"
    text += "//SYSPRINT DD SYSOUT=*\n//SYSTERM  DD SYSOUT=*\n//SYSIN    DD DUMMY\n"
    return text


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
        env["LD_LIBRARY_PATH"] = os.pathsep.join([os.path.join(base, "lib"), os.path.join(base, "lib", "hercules"), env.get("LD_LIBRARY_PATH", "")])
        env["HERCULES_RC"] = "scripts/ipl.rc"
        env.setdefault("REP101A", "specific")
        env.setdefault("CMD101A", "02")
        self.log = tempfile.NamedTemporaryFile(prefix="tk5-hercules-", suffix=".log", delete=False)
        self.process = subprocess.Popen(["hercules", "-d", "-f", "conf/tk5.cnf"], cwd=self.dir, env=env, stdin=subprocess.PIPE,
                                        stdout=self.log, stderr=subprocess.STDOUT, start_new_session=True)
        if not self.wait_log(r"\$HASP309\s+INIT\s+1\s+INACTIVE", 600):
            self.stop()
            raise SystemExit("MVS did not come up (Hercules log: %s)" % self.log.name)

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

    def stop(self):
        """Shuts MVS down (TK5's shutdown script ends Hercules), then ends
        the Hercules this harness started if it is still there.  Hercules
        reads its console until end of file even after it terminates
        (HHC01412I), so the console is closed then."""
        if not self.process:
            return
        if self.process.poll() is None:
            try:
                self.console("script scripts/shutdown")
                self.wait_log(r"HHC01412I", 600)
                self.process.stdin.close()
                self.process.wait(timeout=60)
            except (OSError, subprocess.TimeoutExpired):
                os.killpg(self.process.pid, signal.SIGTERM)
                self.process.wait(timeout=60)
        self.log.close()
        os.unlink(self.log.name)
        self.process = None

    def submit(self, name, jcl):
        """Sends the job and returns its printed output."""
        for number, line in enumerate(jcl.splitlines(), 1):
            if line.startswith("//") and len(line) > 71:
                raise SystemExit("job %s, line %d: a JCL statement past column 71" % (name, number))
        start = os.path.getsize(self.printer) if os.path.exists(self.printer) else 0
        with socket.create_connection((self.host, self.port)) as reader:
            reader.sendall(jcl.encode("latin-1"))
        end = re.compile(r"\*\*\*\*A\s+END\s+JOB\s+\d+\s+%s\s" % re.escape(name))
        for _ in range(1800):
            time.sleep(1)
            if os.path.getsize(self.printer) > start:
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
        for index, path in enumerate(chunk):
            code = codes.get("A%d" % index)
            if code != 0:
                failed += 1
                print("RC %s %s" % ("none" if code is None else code, path))
        if failed and args.listing:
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
        position = 0
        with open(args.expect, encoding="latin-1") as expected:
            for line in expected.read().splitlines():
                found = text.find(line, position)
                if found < 0:
                    print("missing output line: %s" % line)
                    failed = True
                    break
                position = found + len(line)
    return 1 if failed else 0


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
    args = parser.parse_args()
    tk5 = Tk5(args)
    if args.start:
        tk5.start()
    try:
        return command_asm(tk5, args) if args.command == "asm" else command_run(tk5, args)
    finally:
        tk5.stop()


if __name__ == "__main__":
    sys.exit(main())
