#!/usr/bin/env python3
"""Random bit-field records, laid out by MCC and by the reference compiler.

Generates COUNT records of random members (bit-fields of every integer type
and width, named and unnamed, zero-width ones, plain members, nested records,
unions, some under #pragma pack), prints each record's size, alignment and its bytes
with every field set to all ones, and compares MCC's program with the
reference compiler's, both run under qemu-user.

Builds and runs through tests/run_qemu.py's target rows (reference compiler,
linker, sysroot layout, QEMU).

Usage: bitfield_layout_fuzz.py --mcc samples/mcc/mcc --arch m68k --sysroot DIR [--mcc-flags=-mcpu=68040]
           [--count 200] [--seed 1]
"""
import argparse
import random
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

TYPES = [("char", 8), ("unsigned char", 8), ("short", 16), ("unsigned short", 16), ("int", 32), ("unsigned", 32),
         ("long long", 64), ("unsigned long long", 64)]


def record(rng, index, nested):
    kind = "union" if rng.random() < 0.15 else "struct"
    members, setters = [], []
    for m in range(rng.randint(1, 6)):
        name = "m%d" % m
        choice = rng.random()
        type_name, bits = rng.choice(TYPES)
        if choice < 0.6:
            width = rng.choice([1, 3, 7, 8, 9, 15, 16, 17, 24, 31, 32, 33, 40, 63, 64])
            width = min(width, bits)
            if rng.random() < 0.25:
                members.append("%s : %d;" % (type_name, width))
            else:
                members.append("%s %s : %d;" % (type_name, name, width))
                setters.append("v.%s = -1;" % name)
        elif choice < 0.7:
            members.append("%s : 0;" % type_name)
        elif choice < 0.8 and nested:
            members.append("struct r%d %s;" % (rng.choice(nested), name))
            setters.append("memset(&v.%s, 0xa5, sizeof v.%s);" % (name, name))
        else:
            members.append("%s %s;" % (type_name, name))
            setters.append("v.%s = (%s)-1;" % (name, type_name))
    if not setters:
        members.append("char tail;")
        setters.append("v.tail = 1;")
    packed = rng.random() < 0.1
    text = ("#pragma pack(1)\n" if packed else "") + "%s r%d { %s };\n" % (kind, index, " ".join(members))
    text += "#pragma pack()\n" if packed else ""
    if kind == "union":
        setters = setters[:1]
    return kind, text, setters


def program(count, seed):
    rng = random.Random(seed)
    lines = ["#include <stdio.h>", "#include <string.h>", "#include <stddef.h>"]
    shows, structs = [], []
    for index in range(count):
        kind, text, setters = record(rng, index, structs)
        lines.append(text)
        if kind == "struct":
            structs.append(index)
        shows.append("    { %s r%d v; memset(&v, 0, sizeof v); %s show(\"r%d\", &v, sizeof v, offsetof(struct { char c; %s r%d t; }, t)); }"
                     % (kind, index, " ".join(setters), index, kind, index))
    lines.append("static void show(const char *name, const void *p, size_t size, size_t align)\n{\n"
                 "    const unsigned char *b = p;\n    printf(\"%s %u %u:\", name, (unsigned)size, (unsigned)align);\n"
                 "    for (size_t i = 0; i < size; i++)\n        printf(\" %02x\", b[i]);\n    printf(\"\\n\");\n}")
    lines.append("int main(void)\n{")
    lines.extend(shows)
    lines.append("    return 0;\n}")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mcc", required=True)
    parser.add_argument("--arch", required=True, help="A target of tests/run_qemu.py (its reference compiler, linker and QEMU)")
    parser.add_argument("--sysroot", required=True)
    parser.add_argument("--cc", default="", help="The reference compiler (default: the row's)")
    parser.add_argument("--mcc-flags", default="")
    parser.add_argument("--qemu-cpu", default="")
    parser.add_argument("--count", type=int, default=200)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tests"))
    import run_qemu
    target = run_qemu.TARGETS[args.arch]
    gnu_as = ["-fno-integrated-as"] if target.get("assembler") == "gnu" else []
    qemu = run_qemu.qemu_command(shutil.which(target["qemu"]) or target["qemu"], args.sysroot, args.qemu_cpu)
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        source = work / "layouts.c"
        source.write_text(program(args.count, args.seed))
        outputs = []
        for compiler in ("reference", "mcc"):
            binary = work / compiler
            inputs = ["-std=gnu99", "-w", str(source)]
            if compiler == "mcc":
                assembly = work / "mcc.s"
                generate = run_qemu.mcc_command(args.mcc, target["mcc"], "gnu99", "1", [str(source)], str(assembly), args.mcc_flags.split())
                if subprocess.run(generate, capture_output=True).returncode:
                    print("MCC failed on the seed's program", file=sys.stderr)
                    return 2
                inputs = gnu_as + [str(assembly)]
            build = run_qemu.link_command(args.cc, args.arch, args.sysroot, inputs, str(binary))
            built = subprocess.run([str(part) for part in build], capture_output=True, text=True)
            if built.returncode:
                print("%s build failed:\n%s" % (compiler, built.stderr[-2000:]), file=sys.stderr)
                return 2
            outputs.append(subprocess.run([str(part) for part in qemu + [binary]], capture_output=True, text=True).stdout.splitlines())
        differing = [(r, m) for r, m in zip(*outputs) if r != m]
        for reference, mcc in differing[:20]:
            print("reference %s\nmcc       %s" % (reference, mcc))
        print("%d records, %d differ" % (len(outputs[0]), len(differing)))
        return 1 if differing or len(outputs[0]) != len(outputs[1]) else 0


if __name__ == "__main__":
    sys.exit(main())
