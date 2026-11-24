#!/usr/bin/env python3
"""Print every string a Speed.elf function builds with lis+addi/ori, in order, next to the
call that follows it. Handy for tracing load order (file names, package names).

usage: gc_fnstrings.py <mangled symbol> [...]
"""
import os
import subprocess
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ELF = os.path.join(ROOT, "Gamecube Files", "Speed.elf")
b = open(ELF, "rb").read()
shoff, = struct.unpack_from(">I", b, 0x20)
se, sn, _ = struct.unpack_from(">HHH", b, 0x2E)
secs = [struct.unpack_from(">IIIIIIIIII", b, shoff + i * se) for i in range(sn)]


def cstr(a):
    for s in secs:
        if s[3] and s[3] <= a < s[3] + s[5] and s[1] != 8:
            o = s[4] + a - s[3]
            e = b.find(b"\0", o, o + 200)
            t = b[o:e] if e > o else b""
            if len(t) >= 3 and all(32 <= c < 127 for c in t):
                return t.decode()
    return None


for sym in sys.argv[1:]:
    print("==", sym)
    out = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gc_disasm.py"), sym],
                         capture_output=True, text=True).stdout
    hi = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) < 3:
            continue
        w = int(p[1], 16)
        op, rd, ra = w >> 26, (w >> 21) & 31, (w >> 16) & 31
        if op == 15 and ra == 0:
            hi[rd] = (w & 0xFFFF) << 16
        elif op in (14, 24) and ra in hi:
            imm = w & 0xFFFF
            if op == 14 and imm & 0x8000:
                imm -= 0x10000
            v = (hi[ra] + imm) & 0xFFFFFFFF
            t = cstr(v)
            if t:
                print("  %s  r%d = %08x \"%s\"" % (p[0], rd, v, t))
        elif "; " in line and " bl " in " " + line:
            print("  %s  bl %s" % (p[0], line.split("; ")[-1]))
