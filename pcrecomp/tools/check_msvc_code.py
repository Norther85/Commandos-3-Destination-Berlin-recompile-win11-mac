"""Looks through compiled objects for wrong code that cl 19.44 writes at /O2.

    check_msvc_code.py BUILD_DIR        (dumpbin has to be on the PATH, as in build.cmd)

The address `reg * 2 + 2K` becomes [reg + b + K] with b = reg + K, and in a loop the `lea b, [reg + K]`
that makes b comes after the first access through it:

    movzx eax, word ptr [ecx+esi+237C6Bh]
    lea   esi, [ecx+237C6Bh]

EarthSiege 2 crashed on it now and then (0x00412586, a table of 16-bit numbers), and read wrong numbers
without a crash the rest of the time. pcrecomp_gen.cmake switches off the pass that does it; this makes
sure that another compiler version does not bring it back. Six million instructions take 4 seconds.
Exit code 1 if something was found.
"""
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ACCESS = re.compile(r"\[(e\w\w)\+(e\w\w)\+([0-9A-F]+)h\]")
LEA = re.compile(r"lea\s+(e\w\w),\[(e\w\w)\+([0-9A-F]+)h\]")


def scan(path):
    found, symbol, before, count = [], "", [], 0
    p = subprocess.Popen(["dumpbin", "/nologo", "/disasm:nobytes", path], stdout=subprocess.PIPE, text=True, errors="replace")
    for line in p.stdout:
        if line[:1] == "_":
            symbol, before = line.strip(), []
        if not line.startswith("  0"):
            continue
        count += 1
        m = LEA.search(line)
        if m and m[1] != m[2]:
            for old in before:
                if any(a[3] == m[3] and {a[1], a[2]} == {m[1], m[2]} for a in ACCESS.finditer(old)):
                    found.append("%s %s %s | %s" % (os.path.basename(path), symbol, old.strip(), line.strip()))
        before = (before + [line])[-6:]
    if p.wait():
        raise SystemExit("dumpbin failed on " + path)
    return count, found


def main():
    objects = [os.path.join(d, f) for d, _, fs in os.walk(sys.argv[1]) for f in fs if f.endswith(".obj")]
    if not objects:
        raise SystemExit("no objects in " + sys.argv[1])
    with ThreadPoolExecutor(min(6, os.cpu_count() or 1)) as pool:
        results = list(pool.map(scan, objects))
    found = [f for _, fs in results for f in fs]
    print("machine code: %d objects, %d instructions, %d suspicious" % (len(objects), sum(c for c, _ in results), len(found)))
    for f in found:
        print("  WRONG CODE? " + f)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
